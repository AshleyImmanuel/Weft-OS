# ADR-0040: Framebuffer Architecture, Pixel Formats, and Surface Abstraction

## Status
ACCEPTED

## Context
With the completion of Stage E (Phases N01–N12) providing the low-level network drivers, protocol stack, socket layer, and core network daemons, Zefite OS begins **Stage F: Graphics Subsystem, Compositor, Input Pipeline, and Desktop Shell (Phases G01–G16)**.

The graphics architecture must satisfy several foundational design drivers:
1. **Hardware Agnosticism**: Early bootloaders (UEFI GOP, Multiboot VBE) provide a linear physical framebuffer (`struct zefite_framebuffer` in `struct zefite_boot_info`). The graphics subsystem must operate on generic linear framebuffers without hardcoding vendor-specific GPU microcode or proprietary drivers.
2. **Deterministic Software Rendering**: Graphics primitives (pixel plotting, rectangle filling, line rasterization, bit-block transfers) must be implemented clean-room in freestanding C99, with strict bounds clipping to prevent buffer overruns or memory corruption.
3. **Double-Buffering & Zero-Tearing**: Writing directly to uncacheable PCI MMIO hardware video memory causes screen tearing, flickering, and substantial CPU bus stalls due to unaligned access overhead. The architecture must mandate an offscreen backbuffer in cacheable system RAM with atomic or linear burst presentation (`fb_present`).
4. **Color & Alpha Compositing**: Modern user interfaces require 32-bit packed color representations supporting alpha channel transparency and Porter-Duff source-over alpha blending (`color_blend_over`).
5. **Unified Device Model Integration**: Displays must integrate into the kernel's device topology manager (`devmgr`) with class `DEV_CLASS_DISPLAY` as `"fb0"`.

## Decision

### 1. Pixel Format Representation
The graphics engine supports five standard pixel formats:
- `PIXEL_FORMAT_RGBA8888` (32 bpp, 4 bytes/pixel: R, G, B, A in byte order)
- `PIXEL_FORMAT_BGRA8888` (32 bpp, 4 bytes/pixel: B, G, R, A, standard for UEFI GOP / VESA VBE)
- `PIXEL_FORMAT_RGB888` (24 bpp, 3 bytes/pixel)
- `PIXEL_FORMAT_BGR888` (24 bpp, 3 bytes/pixel)
- `PIXEL_FORMAT_RGB565` (16 bpp, 2 bytes/pixel: 5 bits Red, 6 bits Green, 5 bits Blue)

### 2. 32-Bit Color Representation (`color_t`)
Packed 32-bit `0xAARRGGBB` format:
- Alpha: Bits 24–31 (`COLOR_GET_A`)
- Red: Bits 16–23 (`COLOR_GET_R`)
- Green: Bits 8–15 (`COLOR_GET_G`)
- Blue: Bits 0–7 (`COLOR_GET_B`)
- Porter-Duff Source-Over Alpha Blending:
  ```c
  out_color = (src_color * src_alpha + dst_color * (255 - src_alpha)) / 255;
  ```

### 3. 2D Geometry & Rectangles
Basic integer coordinates and rectangles:
- `point_t`: `int32_t x`, `int32_t y`.
- `rect_t`: `int32_t x`, `int32_t y`, `int32_t width`, `int32_t height`.
- Geometric operations: `rect_intersect`, `rect_contains_point`, `rect_union`, `rect_is_empty`.

### 4. Software Surface Abstraction (`surface_t`)
A generic linear 2D drawing canvas:
```c
typedef struct surface {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;            /* Stride in bytes per scanline */
    uint8_t  bpp;              /* Bits per pixel (16, 24, 32) */
    uint8_t  bytes_per_pixel;  /* 2, 3, 4 */
    pixel_format_t format;
    uint32_t flags;            /* SURFACE_FLAG_OWNS_BUFFER, SURFACE_FLAG_HARDWARE_FB */
    void     *pixels;          /* Pointer to pixel buffer */
    rect_t   clip;             /* Active clipping boundary */
    spinlock_t lock;
} surface_t;
```

### 5. Raster Operations & Bounds Safety
All drawing routines enforce strict clipping against `surface->clip`:
- `surface_put_pixel`: Checks coordinates against `clip`; converts 32-bit `color_t` into target pixel format.
- `surface_get_pixel`: Reads raw pixel and returns normalized `color_t`.
- `surface_clear` / `surface_fill_rect`: Fills clipped rectangle with solid color.
- `surface_draw_rect`: Outlines rectangle with specified line width.
- `surface_draw_line`: Implements Bresenham's line algorithm with per-pixel clipping.
- `surface_blit` / `surface_blit_rect`: Transfers pixels from source surface to destination surface, performing format conversion and alpha blending when source has an alpha channel.

### 6. Framebuffer Device (`fb_device_t`)
Extends `device_t` with `dev_class = DEV_CLASS_DISPLAY`:
- Registered as `"fb0"`.
- Contains:
  - `frontbuffer`: Surface mapped to hardware linear framebuffer.
  - `backbuffer`: Offscreen surface allocated in cacheable kernel RAM.
- Operations:
  - `fb_present(fb)`: Copies dirty/full backbuffer scanlines to frontbuffer.
  - `fb_present_rect(fb, rect)`: Copies dirty sub-rectangle.
  - Standard IOCTLs (`FB_IOCTL_GET_INFO`, `FB_IOCTL_SWAP_BUFFERS`).

## Consequences
- Establishes a rock-solid, memory-safe foundation for Stage F windowing and compositor layers.
- Guarantees 100% deterministic software rasterization testable in unit tests without hardware displays or hypervisors.
- Eliminates screen tearing via offscreen double-buffering.
