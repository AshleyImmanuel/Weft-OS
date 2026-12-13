#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/irq.h"
#include "zefite/arch/x86_64/pic.h"

/* Mock controller state for host testing */
static int mock_init_called = 0;
static int mock_eoi_count = 0;
static uint8_t mock_last_eoi_irq = 0xFF;
static uint8_t mock_enabled_irq = 0xFF;
static uint8_t mock_disabled_irq = 0xFF;
static bool mock_spurious_flag = false;
static char mock_trace[16];
static size_t mock_trace_len = 0;
static int mock_resched_count = 0;

static void mock_ctrl_init(void) {
    mock_init_called++;
}

static void mock_ctrl_enable_irq(uint8_t irq) {
    mock_enabled_irq = irq;
}

static void mock_ctrl_disable_irq(uint8_t irq) {
    mock_disabled_irq = irq;
}

static void mock_ctrl_send_eoi(uint8_t irq) {
    mock_eoi_count++;
    mock_last_eoi_irq = irq;
    if (mock_trace_len < sizeof(mock_trace)) {
        mock_trace[mock_trace_len++] = 'E';
    }
}

static bool mock_ctrl_is_spurious(uint8_t irq) {
    (void)irq;
    return mock_spurious_flag;
}

static const interrupt_controller_t mock_controller = {
    .name = "Mock Controller",
    .init = mock_ctrl_init,
    .enable_irq = mock_ctrl_enable_irq,
    .disable_irq = mock_ctrl_disable_irq,
    .send_eoi = mock_ctrl_send_eoi,
    .is_spurious = mock_ctrl_is_spurious,
};

static int handler_irq1_called = 0;
static void test_handler_irq1(const struct interrupt_frame *frame) {
    assert(frame != NULL);
    assert(frame->int_no == 33);
    handler_irq1_called++;
}

static void test_irq_registration_and_dispatch(void) {
    mock_init_called = 0;
    mock_eoi_count = 0;
    mock_last_eoi_irq = 0xFF;
    mock_spurious_flag = false;
    handler_irq1_called = 0;

    irq_set_controller(&mock_controller);
    irq_init();
    assert(mock_init_called == 1);
    assert(irq_get_controller() == &mock_controller);

    /* Register handler for IRQ 1 */
    int rc = irq_register_handler(1, test_handler_irq1);
    assert(rc == 0);
    assert(irq_get_handler(1) == test_handler_irq1);

    /* Test enable / disable dispatch to controller */
    irq_enable(1);
    assert(mock_enabled_irq == 1);
    irq_disable(1);
    assert(mock_disabled_irq == 1);

    /* Create synthetic interrupt frame for vector 33 (IRQ 1) */
    struct interrupt_frame frame = {0};
    frame.int_no = 33;
    frame.rip = 0x100500;

    irq_dispatch(&frame);

    assert(handler_irq1_called == 1);
    assert(irq_get_count(1) == 1);
    assert(mock_eoi_count == 1);
    assert(mock_last_eoi_irq == 1);

    /* Unregister handler and dispatch again */
    rc = irq_unregister_handler(1);
    assert(rc == 0);
    assert(irq_get_handler(1) == NULL);

    uint64_t unhandled_before = irq_get_unhandled_count();
    irq_dispatch(&frame);
    assert(handler_irq1_called == 1); /* Handler should not have been called */
    assert(irq_get_unhandled_count() == unhandled_before + 1);
    assert(mock_eoi_count == 2); /* EOI must still be sent */

    printf("[PASS] test_irq_registration_and_dispatch\n");
}

static void test_irq_spurious_handling(void) {
    mock_init_called = 0;
    mock_eoi_count = 0;
    mock_last_eoi_irq = 0xFF;
    mock_spurious_flag = true;

    irq_set_controller(&mock_controller);
    irq_init();

    /* Dispatch Master Spurious IRQ 7 (vector 39) */
    struct interrupt_frame frame7 = {0};
    frame7.int_no = 39;

    uint64_t spurious_before = irq_get_spurious_count();
    irq_dispatch(&frame7);

    assert(irq_get_spurious_count() == spurious_before + 1);
    assert(mock_eoi_count == 0); /* Master spurious IRQ 7 receives NO EOI */

    /* Dispatch Slave Spurious IRQ 15 (vector 47) */
    struct interrupt_frame frame15 = {0};
    frame15.int_no = 47;

    irq_dispatch(&frame15);
    assert(irq_get_spurious_count() == spurious_before + 2);
    assert(mock_eoi_count == 1);
    assert(mock_last_eoi_irq == 2); /* Slave spurious IRQ 15 receives EOI to master cascade line 2 */

    mock_spurious_flag = false;
    printf("[PASS] test_irq_spurious_handling\n");
}

static void test_irq_bounds(void) {
    irq_set_controller(&mock_controller);
    irq_init();

    assert(irq_register_handler(16, test_handler_irq1) == -1);
    assert(irq_register_handler(255, test_handler_irq1) == -1);
    assert(irq_unregister_handler(16) == -1);
    assert(irq_get_handler(16) == NULL);
    assert(irq_get_count(16) == 0);

    /* Dispatch frame with CPU exception vector (< 32) */
    uint64_t unhandled_before = irq_get_unhandled_count();
    struct interrupt_frame frame_ex = {0};
    frame_ex.int_no = 14; /* Page fault */
    irq_dispatch(&frame_ex);
    assert(irq_get_unhandled_count() == unhandled_before + 1);

    /* Dispatch frame with vector > 47 */
    struct interrupt_frame frame_high = {0};
    frame_high.int_no = 48;
    irq_dispatch(&frame_high);
    assert(irq_get_unhandled_count() == unhandled_before + 2);

    /* Dispatch NULL frame */
    irq_dispatch(NULL);

    printf("[PASS] test_irq_bounds\n");
}

static void test_pic_mask_math(void) {
    uint16_t mask = 0xFFFF;
    assert(pic_compute_master_mask(mask) == 0xFF);
    assert(pic_compute_slave_mask(mask) == 0xFF);

    /* Unmask IRQ 0 (timer) */
    mask = pic_compute_unmask(mask, 0);
    assert(mask == 0xFFFE);
    assert(pic_compute_master_mask(mask) == 0xFE);
    assert(pic_compute_slave_mask(mask) == 0xFF);

    /* Re-mask IRQ 0 */
    mask = pic_compute_mask(mask, 0);
    assert(mask == 0xFFFF);

    /* Unmask IRQ 12 (mouse on slave PIC) */
    mask = pic_compute_unmask(mask, 12);
    /* In 16-bit mask: bit 12 cleared, and bit 2 (cascade) cleared */
    assert((mask & (1U << 12)) == 0);
    assert((mask & (1U << 2)) == 0);
    /* Slave mask: bit 4 (12 - 8) is cleared -> 1110 1111b = 0xEF */
    assert(pic_compute_slave_mask(mask) == 0xEF);
    /* Master mask: bit 2 is cleared -> 1111 1011b = 0xFB */
    assert(pic_compute_master_mask(mask) == 0xFB);

    /* Boundary checks for mask computation */
    assert(pic_compute_unmask(0xFFFF, 16) == 0xFFFF);
    assert(pic_compute_mask(0x0000, 16) == 0x0000);

    printf("[PASS] test_pic_mask_math\n");
}

static void mock_resched_hook(void) {
    assert(!irq_in_dispatch());
    assert(!irq_is_resched_pending());
    mock_resched_count++;
    if (mock_trace_len < sizeof(mock_trace)) {
        mock_trace[mock_trace_len++] = 'R';
    }
}

static void resched_requesting_handler(const struct interrupt_frame *frame) {
    (void)frame;
    assert(irq_in_dispatch());
    if (mock_trace_len < sizeof(mock_trace)) {
        mock_trace[mock_trace_len++] = 'H';
    }
    irq_request_reschedule();
    /* EOI and resched hook must not have executed yet while inside handler */
    assert(mock_resched_count == 0);
}

static void nested_inner_handler(const struct interrupt_frame *frame) {
    (void)frame;
    assert(irq_in_dispatch());
    if (mock_trace_len < sizeof(mock_trace)) {
        mock_trace[mock_trace_len++] = 'h';
    }
    irq_request_reschedule();
    assert(mock_resched_count == 0);
}

static void nested_outer_handler(const struct interrupt_frame *frame) {
    (void)frame;
    assert(irq_in_dispatch());
    if (mock_trace_len < sizeof(mock_trace)) {
        mock_trace[mock_trace_len++] = 'H';
    }
    struct interrupt_frame inner_frame = {0};
    inner_frame.int_no = IRQ_BASE_VECTOR + 4;
    irq_dispatch(&inner_frame);
    /* Resched must still be deferred across inner EOI until outer EOI finishes */
    assert(mock_resched_count == 0);
}

static void test_irq_deferred_reschedule_after_eoi(void) {
    irq_set_controller(&mock_controller);
    irq_init();
    irq_set_resched_hook(mock_resched_hook);

    mock_eoi_count = 0;
    mock_resched_count = 0;
    mock_trace_len = 0;
    mock_spurious_flag = false;

    assert(irq_register_handler(0, resched_requesting_handler) == 0);
    assert(irq_register_handler(1, test_handler_irq1) == 0);

    struct interrupt_frame frame0 = {0};
    frame0.int_no = IRQ_BASE_VECTOR + 0;
    irq_dispatch(&frame0);

    assert(mock_eoi_count == 1);
    assert(mock_resched_count == 1);
    assert(mock_trace_len == 3);
    assert(mock_trace[0] == 'H');
    assert(mock_trace[1] == 'E');
    assert(mock_trace[2] == 'R');
    assert(!irq_in_dispatch());
    assert(!irq_is_resched_pending());

    /* Dispatch without reschedule request: EOI only, no resched hook */
    mock_trace_len = 0;
    handler_irq1_called = 0;
    struct interrupt_frame frame1 = {0};
    frame1.int_no = IRQ_BASE_VECTOR + 1;
    irq_dispatch(&frame1);
    assert(handler_irq1_called == 1);
    assert(mock_eoi_count == 2);
    assert(mock_resched_count == 1);
    assert(mock_trace_len == 1);
    assert(mock_trace[0] == 'E');

    /* Nested dispatch: reschedule stays deferred until outermost EOI */
    mock_trace_len = 0;
    mock_resched_count = 0;
    assert(irq_register_handler(3, nested_outer_handler) == 0);
    assert(irq_register_handler(4, nested_inner_handler) == 0);

    struct interrupt_frame outer_frame = {0};
    outer_frame.int_no = IRQ_BASE_VECTOR + 3;
    irq_dispatch(&outer_frame);

    assert(mock_eoi_count == 4);
    assert(mock_resched_count == 1);
    assert(mock_trace_len == 5);
    assert(mock_trace[0] == 'H');
    assert(mock_trace[1] == 'h');
    assert(mock_trace[2] == 'E');
    assert(mock_trace[3] == 'E');
    assert(mock_trace[4] == 'R');

    irq_set_resched_hook(NULL);
    printf("[PASS] test_irq_deferred_reschedule_after_eoi\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Interrupt Controller & IRQ Dispatcher\n");
    test_irq_registration_and_dispatch();
    test_irq_spurious_handling();
    test_irq_bounds();
    test_pic_mask_math();
    test_irq_deferred_reschedule_after_eoi();
    printf("All IRQ unit tests passed successfully!\n");
    return 0;
}
