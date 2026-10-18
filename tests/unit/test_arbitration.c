#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/arbitration.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

/* Callback helpers */
static size_t mock_reclaim_success(size_t requested_units, void *context) {
    size_t *available = (size_t *)context;
    size_t yielded = (requested_units < *available) ? requested_units : *available;
    *available -= yielded;
    return yielded;
}

static size_t mock_reclaim_stubborn(size_t requested_units, void *context) {
    (void)requested_units;
    (void)context;
    return 0; /* Yields nothing */
}

typedef struct {
    uint32_t call_count;
    pressure_level_t last_level;
} notify_record_t;

static int mock_notify_record(arbitration_event_type_t event_type, void *event_data, void *context) {
    notify_record_t *rec = (notify_record_t *)context;
    if (rec && event_type == ARBITRATION_EVENT_PRESSURE_UPDATE) {
        rec->call_count++;
        rec->last_level = (pressure_level_t)(uintptr_t)event_data;
    }
    return 0;
}

static void test_arbitration_init_and_empty(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);

    assert(bus.domain_count == 0);
    assert(bus.history_count == 0);
    assert(bus.total_events == 0);
    assert(bus.oscillation_threshold == 4);

    size_t contacted = 99;
    size_t reclaimed = arbitration_request_reclaim(&bus, 50, 1000, &contacted);
    assert(reclaimed == 0);
    assert(contacted == 0);

    printf("[PASS] test_arbitration_init_and_empty\n");
}

static void test_arbitration_domain_registration(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);

    size_t id1 = 0, id2 = 0, id3 = 0;
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_MM_PAGE, ARBITRATION_PRIO_LOW, 10, NULL, NULL, NULL, &id1) == 0);
    assert(id1 == 1);

    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_FS_BCACHE, ARBITRATION_PRIO_LOW, 150, NULL, NULL, NULL, &id2) == 0);
    assert(id2 == 2);

    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_HEAP, ARBITRATION_PRIO_MEDIUM, 50, NULL, NULL, NULL, &id3) == 0);
    assert(id3 == 3);

    assert(bus.domain_count == 3);

    /* Fill to capacity */
    for (size_t i = 4; i <= ARBITRATION_MAX_DOMAINS; i++) {
        size_t id = 0;
        assert(arbitration_register_domain(&bus, POLICY_DOMAIN_NET, ARBITRATION_PRIO_HIGH, 100, NULL, NULL, NULL, &id) == 0);
        assert(id == i);
    }
    assert(bus.domain_count == ARBITRATION_MAX_DOMAINS);

    /* Exceed capacity */
    size_t overflow_id = 0;
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_SCHED, ARBITRATION_PRIO_HIGH, 100, NULL, NULL, NULL, &overflow_id) == -1);

    /* Unregister domain 2 and re-register */
    assert(arbitration_unregister_domain(&bus, 2) == 0);
    assert(bus.domain_count == ARBITRATION_MAX_DOMAINS - 1);

    size_t new_id = 0;
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_FS_BCACHE, ARBITRATION_PRIO_LOW, 120, NULL, NULL, NULL, &new_id) == 0);
    assert(new_id == 2);
    assert(bus.domain_count == ARBITRATION_MAX_DOMAINS);

    printf("[PASS] test_arbitration_domain_registration\n");
}

static void test_arbitration_reclaim_cost_and_priority_ordering(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);

    size_t avail_a = 100;
    size_t avail_b = 100;
    size_t avail_c = 100;

    size_t id_a = 0, id_b = 0, id_c = 0;

    /* Domain A: Priority LOW (1), Cost 10 -> Score 1010 */
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_MM_PAGE, ARBITRATION_PRIO_LOW, 10,
                                       mock_reclaim_success, NULL, &avail_a, &id_a) == 0);
    arbitration_update_reclaimable(&bus, id_a, 100);

    /* Domain B: Priority LOW (1), Cost 200 -> Score 1200 */
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_FS_BCACHE, ARBITRATION_PRIO_LOW, 200,
                                       mock_reclaim_success, NULL, &avail_b, &id_b) == 0);
    arbitration_update_reclaimable(&bus, id_b, 100);

    /* Domain C: Priority MEDIUM (2), Cost 50 -> Score 2050 */
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_HEAP, ARBITRATION_PRIO_MEDIUM, 50,
                                       mock_reclaim_success, NULL, &avail_c, &id_c) == 0);
    arbitration_update_reclaimable(&bus, id_c, 100);

    /* Request 150 units:
     * Should exhaust Domain A (100 units) and take 50 from Domain B.
     * Domain C (higher priority) must not be touched!
     */
    size_t contacted = 0;
    size_t reclaimed = arbitration_request_reclaim(&bus, 150, 1000, &contacted);
    assert(reclaimed == 150);
    assert(contacted == 2);

    assert(avail_a == 0);
    assert(avail_b == 50);
    assert(avail_c == 100);

    printf("[PASS] test_arbitration_reclaim_cost_and_priority_ordering\n");
}

static void test_arbitration_pressure_broadcast(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);

    notify_record_t rec1 = { 0, PRESSURE_LEVEL_NORMAL };
    notify_record_t rec2 = { 0, PRESSURE_LEVEL_NORMAL };

    size_t id1 = 0, id2 = 0;
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_MM_PAGE, ARBITRATION_PRIO_LOW, 10,
                                       NULL, mock_notify_record, &rec1, &id1) == 0);
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_FS_BCACHE, ARBITRATION_PRIO_LOW, 10,
                                       NULL, mock_notify_record, &rec2, &id2) == 0);

    assert(arbitration_broadcast_pressure(&bus, PRESSURE_LEVEL_CRITICAL, 2000) == 0);

    assert(rec1.call_count == 1);
    assert(rec1.last_level == PRESSURE_LEVEL_CRITICAL);
    assert(rec2.call_count == 1);
    assert(rec2.last_level == PRESSURE_LEVEL_CRITICAL);

    assert(arbitration_get_history_count(&bus) == 1);
    arbitration_event_t ev;
    assert(arbitration_get_event(&bus, 0, &ev) == 0);
    assert(ev.event_type == ARBITRATION_EVENT_PRESSURE_UPDATE);
    assert(ev.details == PRESSURE_LEVEL_CRITICAL);

    printf("[PASS] test_arbitration_pressure_broadcast\n");
}

static void test_arbitration_oscillation_detection_and_dampening(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);
    arbitration_set_oscillation_threshold(&bus, 4);

    size_t avail_a = 1000;
    size_t avail_b = 1000;

    size_t id_a = 0, id_b = 0;
    /* Domain A: Cost 10 (Clean pages) */
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_MM_PAGE, ARBITRATION_PRIO_LOW, 10,
                                       mock_reclaim_success, NULL, &avail_a, &id_a) == 0);
    /* Domain B: Cost 300 (Dirty disk cache) */
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_FS_BCACHE, ARBITRATION_PRIO_LOW, 300,
                                       mock_reclaim_success, NULL, &avail_b, &id_b) == 0);

    /* Alternate reclaims by manually balancing reclaimable quotas:
     * Cycle 1: Reclaim from A
     * Cycle 2: Reclaim from B
     * Cycle 3: Reclaim from A
     * Cycle 4: Reclaim from B -> Triggers oscillation detection!
     */
    arbitration_update_reclaimable(&bus, id_a, 10);
    arbitration_update_reclaimable(&bus, id_b, 0);
    arbitration_request_reclaim(&bus, 10, 1000, NULL);

    arbitration_update_reclaimable(&bus, id_a, 0);
    arbitration_update_reclaimable(&bus, id_b, 10);
    arbitration_request_reclaim(&bus, 10, 1100, NULL);

    arbitration_update_reclaimable(&bus, id_a, 10);
    arbitration_update_reclaimable(&bus, id_b, 0);
    arbitration_request_reclaim(&bus, 10, 1200, NULL);

    arbitration_update_reclaimable(&bus, id_a, 0);
    arbitration_update_reclaimable(&bus, id_b, 10);
    arbitration_request_reclaim(&bus, 10, 1300, NULL);

    /* Verify oscillation was detected */
    assert(bus.oscillations_detected == 1);

    /* Higher cost domain B must be dampened */
    assert(arbitration_is_domain_dampened(&bus, id_b) == true);
    assert(arbitration_is_domain_dampened(&bus, id_a) == false);

    /* When both have available units, the dampened domain B must be skipped */
    arbitration_update_reclaimable(&bus, id_a, 50);
    arbitration_update_reclaimable(&bus, id_b, 50);

    size_t prev_avail_b = avail_b;
    arbitration_request_reclaim(&bus, 30, 1400, NULL);

    /* Domain A was reclaimed from; Domain B remained untouched due to dampening */
    assert(avail_b == prev_avail_b);

    /* Clear dampening manually */
    arbitration_clear_dampening(&bus);
    assert(arbitration_is_domain_dampened(&bus, id_b) == false);

    printf("[PASS] test_arbitration_oscillation_detection_and_dampening\n");
}

static void test_arbitration_circular_history_wrapping(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);

    size_t avail = 1000;
    size_t id = 0;
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_MM_PAGE, ARBITRATION_PRIO_LOW, 10,
                                       mock_reclaim_success, NULL, &avail, &id) == 0);

    /* Generate 40 reclaim events */
    for (size_t i = 0; i < 40; i++) {
        arbitration_update_reclaimable(&bus, id, 1);
        arbitration_request_reclaim(&bus, 1, 1000 + i, NULL);
    }

    assert(arbitration_get_history_count(&bus) == ARBITRATION_HISTORY_CAPACITY);
    assert(bus.total_events == 40);

    /* Verify strict chronological ordering from oldest to newest */
    uint64_t prev_ts = 0;
    for (size_t i = 0; i < ARBITRATION_HISTORY_CAPACITY; i++) {
        arbitration_event_t ev;
        assert(arbitration_get_event(&bus, i, &ev) == 0);
        assert(ev.timestamp_ms >= prev_ts);
        prev_ts = ev.timestamp_ms;
    }

    /* Out of bounds access */
    arbitration_event_t invalid;
    assert(arbitration_get_event(&bus, 32, &invalid) == -1);

    printf("[PASS] test_arbitration_circular_history_wrapping\n");
}

static void test_arbitration_edge_cases(void) {
    arbitration_bus_t bus;
    arbitration_bus_init(&bus);

    /* Stubborn domain that yields nothing */
    size_t id = 0;
    assert(arbitration_register_domain(&bus, POLICY_DOMAIN_HEAP, ARBITRATION_PRIO_LOW, 10,
                                       mock_reclaim_stubborn, NULL, NULL, &id) == 0);
    arbitration_update_reclaimable(&bus, id, 100);

    /* Reclaim should gracefully terminate without infinite loop */
    size_t reclaimed = arbitration_request_reclaim(&bus, 50, 1000, NULL);
    assert(reclaimed == 0);

    /* Invalid domain queries */
    assert(arbitration_is_domain_dampened(&bus, 0) == false);
    assert(arbitration_is_domain_dampened(&bus, 99) == false);
    assert(arbitration_unregister_domain(&bus, 99) == -1);
    assert(arbitration_update_reclaimable(&bus, 99, 10) == -1);

    printf("[PASS] test_arbitration_edge_cases\n");
}

int main(void) {
    printf("=== Zefite OS EXP04: Cross-Subsystem Arbitration Bus Unit Tests ===\n");

    test_arbitration_init_and_empty();
    test_arbitration_domain_registration();
    test_arbitration_reclaim_cost_and_priority_ordering();
    test_arbitration_pressure_broadcast();
    test_arbitration_oscillation_detection_and_dampening();
    test_arbitration_circular_history_wrapping();
    test_arbitration_edge_cases();

    printf("All EXP04 Arbitration Bus tests passed successfully.\n");
    return 0;
}
