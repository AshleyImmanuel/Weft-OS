# ADR-0041: Double-Buffering Presentation Sync, Damage Tracking, and Dirty Rectangle Batching

## Status
ACCEPTED

## Context
Phase G01 established the foundational linear framebuffer device (`fb_device_t`), software surface abstraction (`surface_t`), 5 pixel formats, and rasterization/blitting primitives.

In a graphical desktop operating system, repeatedly copying the entire backbuffer to the uncacheable PCI MMIO frontbuffer on every update incurs unacceptable performance costs:
1. **Bus Contention and MMIO Bottlenecks**: A standard 1080p 32 bpp display requires 8,294,400 bytes per frame (~8.3 MB). A naive 60 Hz full-frame copy moves ~500 MB/s across the host-PCI bus. Because video memory MMIO lacks CPU cache buffering, uncoalesced bus writes induce CPU stalls and memory controller bottlenecks.
2. **Localized UI Damage Characteristics**: In desktop workloads, typical interactive updates touch only small fractions of the display:
   - Blinking a text terminal cursor or typing a glyph touches ~10x20 pixels (800 bytes).
   - Moving a mouse pointer touches ~32x32 pixels (~4 KB).
   - Updating a clock applet or network widget touches ~100x24 pixels (~9.6 KB).
   - Full-frame copying for such localized events results in >99.9% redundant data movement.
3. **Double-Buffering Presentation Synchronization**: Applications and the compositor render asynchronously to the offscreen backbuffer in cacheable system RAM. Frontbuffer updates must be synchronized and paced to prevent visual tearing while minimizing MMIO write operations.

Therefore, Zefite OS requires an explicit **Damage Tracking, Dirty Rectangle Batching, and Presentation Synchronization** architecture.

## Decision

### 1. Bounded Damage Region Model (`damage_region_t`)
To prevent dynamic memory allocations in the critical rendering loop, damage tracking utilizes a bounded, static-capacity region model:
```c
#define DAMAGE_MAX_RECTS 16

typedef struct damage_region {
    rect_t rects[DAMAGE_MAX_RECTS];
    size_t count;
    rect_t bounds;          /* Global bounding box of all damage */
    uint64_t dirty_pixels;  /* Approximate sum of dirty pixels */
    bool is_full_damage;    /* True if whole surface requires redraw */
    spinlock_t lock;
} damage_region_t;
```

### 2. Dirty Rectangle Coalescing & Saturation Heuristics
When new damage is registered via `damage_region_add(damage_region_t *dmg, const rect_t *dirty_rect, const rect_t *clip)`:
1. **Boundary Clamping**: The dirty rectangle is strictly clipped against the surface bounds. If the clipped rectangle is empty, it is discarded.
2. **Overlap & Proximity Merging**: The new rectangle is compared against existing rectangles in the batch:
   - If it overlaps or touches an existing rectangle, they are merged into their minimal bounding union if the union area does not exceed 125% of the sum of their individual areas.
   - If absorbed, the existing entry is updated and overall bounds recalculated.
3. **Capacity Saturation & Degradation**:
   - If the accumulator reaches `DAMAGE_MAX_RECTS` (16) and a new disjoint rectangle cannot be merged, the region automatically degrades by consolidating all entries into the single overall bounding rectangle (`bounds`).
   - If the bounding rectangle covers more than 75% of the total surface area, `is_full_damage` is set, degrading gracefully to a full-screen refresh.
   - This ensures $O(1)$ memory usage and $O(N)$ execution overhead with $N \le 16$, taking < 1 microsecond.

### 3. Damage-Driven Presentation Pipeline
The framebuffer device (`fb_device_t`) embeds a `damage_region_t` and provides specialized presentation routines:
- `fb_mark_damage(fb_device_t *fb, const rect_t *dirty_rect)`: Appends damage to the device accumulator.
- `fb_present_damage(fb_device_t *fb)`:
  - If `is_full_damage` is true or `count == 0` with full refresh flag, copies the entire backbuffer to frontbuffer.
  - Otherwise, iterates over the coalesced rectangle list (`rects[0..count-1]`) and copies only those scanlines from backbuffer RAM to frontbuffer MMIO.
  - Clears the damage region upon completion.
- `fb_present_rect(fb_device_t *fb, const rect_t *rect)`: Directly presents an isolated rectangle and updates damage metrics.

### 4. Telemetry and Bandwidth Savings Tracking
The framebuffer driver tracks presentation efficiency:
```c
typedef struct fb_stats {
    uint64_t frames_presented;
    uint64_t full_flips;
    uint64_t damage_flips;
    uint64_t rects_batched;
    uint64_t bytes_copied;
    uint64_t bytes_saved;
} fb_stats_t;
```
Bandwidth savings ratio is computed as:
$$\text{Savings \%} = \frac{\text{bytes\_saved}}{\text{bytes\_copied} + \text{bytes\_saved}} \times 100$$

### 5. Display IOCTL Extensions
New display control commands added to `zefite/video/framebuffer.h`:
- `FB_IOCTL_MARK_DAMAGE` (`0x5305`): Adds a dirty rectangle to the device damage accumulator.
- `FB_IOCTL_PRESENT_DAMAGE` (`0x5306`): Flushes all pending batched damage regions to the frontbuffer.
- `FB_IOCTL_GET_STATS` (`0x5307`): Retrieves `fb_stats_t` telemetry.
- `FB_IOCTL_RESET_STATS` (`0x5308`): Clears presentation metrics.

## Consequences

### Positive
- **Dramatic Bus Bandwidth Reduction**: Localized UI updates (cursor, text entry, notifications) copy only damaged scanlines, reducing PCI MMIO write volume by up to 99%.
- **Zero Heap Overhead**: Fixed static capacity of 16 rectangles guarantees zero dynamic memory allocations in the rendering pipeline.
- **Strict Bounds Safety**: All incoming damage rectangles are clipped against the target surface bounds, eliminating out-of-bounds writes.
- **Measurable Verification**: Telemetry provides verifiable metrics on bytes copied versus bytes saved.

### Negative / Trade-offs
- Rectangle coalescing requires a small sorting/comparison step (bounded at $N \le 16$, negligible CPU impact).
- Multiple adjacent dirty rects within the same scanlines may perform multiple separate small copies instead of a single contiguous burst. The 125% area heuristic mitigates this.
