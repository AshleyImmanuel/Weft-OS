#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/app_contract.h"

static void test_mock_entry(void *arg) {
    (void)arg;
}

static void test_version_init_and_parsing(void) {
    printf("[test_app_contract] Running test_version_init_and_parsing...\n");

    app_contract_version_t v;
    int rc = app_contract_version_init(&v, 1, 2, 3);
    assert(rc == 0);
    assert(v.major == 1 && v.minor == 2 && v.patch == 3);
    assert(v.prerelease[0] == '\0');

    /* Test valid parsing */
    rc = app_contract_version_parse(&v, "2.4.15");
    assert(rc == 0);
    assert(v.major == 2 && v.minor == 4 && v.patch == 15);

    /* Test version with prerelease */
    rc = app_contract_version_parse(&v, "1.0.0-rc2");
    assert(rc == 0);
    assert(v.major == 1 && v.minor == 0 && v.patch == 0);
    assert(strcmp(v.prerelease, "rc2") == 0);

    /* Test formatting */
    char buf[64];
    rc = app_contract_version_format(&v, buf, sizeof(buf));
    assert(rc == 0);
    assert(strcmp(buf, "1.0.0-rc2") == 0);

    /* Test invalid parsing */
    rc = app_contract_version_parse(&v, "invalid");
    assert(rc == -EINVAL);

    rc = app_contract_version_parse(&v, "1");
    assert(rc == -EINVAL);

    rc = app_contract_version_parse(&v, "1.x.3");
    assert(rc == -EINVAL);

    printf("[test_app_contract] test_version_init_and_parsing passed.\n");
}

static void test_version_comparison_and_compatibility(void) {
    printf("[test_app_contract] Running test_version_comparison_and_compatibility...\n");

    app_contract_version_t v1, v2;
    app_contract_version_init(&v1, 1, 0, 0);
    app_contract_version_init(&v2, 2, 0, 0);
    assert(app_contract_version_compare(&v1, &v2) == -1);
    assert(app_contract_version_compare(&v2, &v1) == 1);
    assert(app_contract_version_compare(&v1, &v1) == 0);

    app_contract_version_init(&v1, 1, 1, 5);
    app_contract_version_init(&v2, 1, 2, 0);
    assert(app_contract_version_compare(&v1, &v2) == -1);

    /* Prerelease comparison: normal version > prerelease version */
    app_contract_version_parse(&v1, "1.0.0-alpha");
    app_contract_version_init(&v2, 1, 0, 0);
    assert(app_contract_version_compare(&v1, &v2) == -1);
    assert(app_contract_version_compare(&v2, &v1) == 1);

    /* SemVer Compatibility Rules */
    app_contract_version_t runtime, app_req;
    app_contract_version_init(&runtime, 1, 4, 2);

    /* App requiring 1.2.0 runs on 1.4.2 */
    app_contract_version_init(&app_req, 1, 2, 0);
    assert(app_contract_is_compatible(&app_req, &runtime) == true);

    /* App requiring 1.4.2 runs on 1.4.2 */
    app_contract_version_init(&app_req, 1, 4, 2);
    assert(app_contract_is_compatible(&app_req, &runtime) == true);

    /* App requiring 1.5.0 cannot run on 1.4.2 */
    app_contract_version_init(&app_req, 1, 5, 0);
    assert(app_contract_is_compatible(&app_req, &runtime) == false);

    /* App requiring 2.0.0 cannot run on 1.4.2 (major mismatch) */
    app_contract_version_init(&app_req, 2, 0, 0);
    assert(app_contract_is_compatible(&app_req, &runtime) == false);

    /* Pre-1.0 checks: 0.3.1 runs on 0.3.5, but not on 0.4.0 */
    app_contract_version_init(&runtime, 0, 3, 5);
    app_contract_version_init(&app_req, 0, 3, 1);
    assert(app_contract_is_compatible(&app_req, &runtime) == true);

    app_contract_version_init(&app_req, 0, 4, 0);
    assert(app_contract_is_compatible(&app_req, &runtime) == false);

    printf("[test_app_contract] test_version_comparison_and_compatibility passed.\n");
}

static void test_metadata_initialization_and_validation(void) {
    printf("[test_app_contract] Running test_metadata_initialization_and_validation...\n");

    app_contract_metadata_t meta;
    int rc = app_contract_metadata_init_defaults(&meta, "org.zefite.terminal", "Terminal", "org.zefite.core");
    assert(rc == 0);
    assert(strcmp(meta.app_id, "org.zefite.terminal") == 0);
    assert(strcmp(meta.name, "Terminal") == 0);
    assert(strcmp(meta.publisher_id, "org.zefite.core") == 0);
    assert(meta.type == APP_TYPE_GUI);
    assert(meta.version.major == 1);

    rc = app_contract_metadata_validate(&meta);
    assert(rc == 0);

    /* Test invalid app_id: no dot */
    app_contract_metadata_t invalid_meta = meta;
    strncpy(invalid_meta.app_id, "terminal", sizeof(invalid_meta.app_id));
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    /* Test invalid app_id: spaces */
    strncpy(invalid_meta.app_id, "org.zefite.terminal app", sizeof(invalid_meta.app_id));
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    /* Test empty name */
    invalid_meta = meta;
    invalid_meta.name[0] = '\0';
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    /* Test empty publisher */
    invalid_meta = meta;
    invalid_meta.publisher_id[0] = '\0';
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    /* Test empty binary path without entry_fn */
    invalid_meta = meta;
    invalid_meta.binary_path[0] = '\0';
    invalid_meta.entry_fn = NULL;
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    /* Providing entry_fn makes it valid even with empty binary path */
    invalid_meta.entry_fn = test_mock_entry;
    assert(app_contract_metadata_validate(&invalid_meta) == 0);

    /* Test zero version */
    invalid_meta = meta;
    invalid_meta.version.major = 0;
    invalid_meta.version.minor = 0;
    invalid_meta.version.patch = 0;
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    /* Test excessive restart count */
    invalid_meta = meta;
    invalid_meta.restart_policy = APP_RESTART_ON_FAILURE;
    invalid_meta.max_restarts = 999;
    assert(app_contract_metadata_validate(&invalid_meta) == -EINVAL);

    printf("[test_app_contract] test_metadata_initialization_and_validation passed.\n");
}

static void test_lifecycle_state_transitions(void) {
    printf("[test_app_contract] Running test_lifecycle_state_transitions...\n");

    app_contract_metadata_t meta;
    app_contract_metadata_init_defaults(&meta, "org.zefite.editor", "Text Editor", "org.zefite.core");

    app_contract_lifecycle_ctx_t ctx;
    int rc = app_contract_lifecycle_init(&ctx, &meta, 101);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_INSTALLED);
    assert(ctx.instance_id == 101);

    /* Disallowed transition: INSTALLED -> RUNNING directly */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);
    assert(rc == -EINVAL);
    assert(ctx.current_state == APP_LIFECYCLE_INSTALLED);

    /* Allowed: INSTALLED -> STARTING */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STARTING);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_STARTING);

    /* Allowed: STARTING -> RUNNING */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_RUNNING);

    /* Allowed: RUNNING -> SUSPENDED */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_SUSPENDED);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_SUSPENDED);

    /* Allowed: SUSPENDED -> RUNNING */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_RUNNING);

    /* Allowed: RUNNING -> STOPPING */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STOPPING);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_STOPPING);

    /* Allowed: STOPPING -> STOPPED */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STOPPED);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_STOPPED);

    /* Disallowed: STOPPED -> SUSPENDED */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_SUSPENDED);
    assert(rc == -EINVAL);

    /* Allowed: STOPPED -> STARTING (re-launch) */
    rc = app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STARTING);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_STARTING);

    printf("[test_app_contract] test_lifecycle_state_transitions passed.\n");
}

static void test_lifecycle_process_exit_and_restart(void) {
    printf("[test_app_contract] Running test_lifecycle_process_exit_and_restart...\n");

    app_contract_metadata_t meta;
    app_contract_metadata_init_defaults(&meta, "org.zefite.sysmon", "System Monitor", "org.zefite.system");
    meta.restart_policy = APP_RESTART_ON_FAILURE;
    meta.max_restarts = 2;

    app_contract_lifecycle_ctx_t ctx;
    app_contract_lifecycle_init(&ctx, &meta, 202);
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STARTING);
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);

    /* Simulate normal exit 0 */
    app_contract_lifecycle_handle_exit(&ctx, 0, false, 5000);
    assert(ctx.current_state == APP_LIFECYCLE_STOPPED);
    assert(ctx.exit_code == 0);
    assert(ctx.crashed == false);
    assert(app_contract_lifecycle_should_restart(&ctx) == false);

    /* Reset to running, simulate crash exit (code 139 / SEGV) */
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STARTING);
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);
    app_contract_lifecycle_handle_exit(&ctx, 139, true, 6000);
    assert(ctx.current_state == APP_LIFECYCLE_CRASHED);
    assert(ctx.exit_code == 139);
    assert(ctx.crashed == true);
    assert(app_contract_lifecycle_should_restart(&ctx) == true);

    /* Trigger Restart #1 */
    int rc = app_contract_lifecycle_trigger_restart(&ctx, 6100);
    assert(rc == 0);
    assert(ctx.current_state == APP_LIFECYCLE_STARTING);
    assert(ctx.restart_tracker.restart_count == 1);

    /* Simulate Crash #2 */
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);
    app_contract_lifecycle_handle_exit(&ctx, 139, true, 7000);
    assert(app_contract_lifecycle_should_restart(&ctx) == true);

    /* Trigger Restart #2 */
    rc = app_contract_lifecycle_trigger_restart(&ctx, 7100);
    assert(rc == 0);
    assert(ctx.restart_tracker.restart_count == 2);

    /* Simulate Crash #3 */
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);
    app_contract_lifecycle_handle_exit(&ctx, 139, true, 8000);
    assert(ctx.current_state == APP_LIFECYCLE_CRASHED);

    /* Max restarts reached: should_restart must be false, trigger returns -EPERM */
    assert(app_contract_lifecycle_should_restart(&ctx) == false);
    rc = app_contract_lifecycle_trigger_restart(&ctx, 8100);
    assert(rc == -EPERM);

    printf("[test_app_contract] test_lifecycle_process_exit_and_restart passed.\n");
}

static void test_lifecycle_heartbeat_and_health(void) {
    printf("[test_app_contract] Running test_lifecycle_heartbeat_and_health...\n");

    app_contract_metadata_t meta;
    app_contract_metadata_init_defaults(&meta, "org.zefite.daemon", "Test Daemon", "org.zefite.system");
    meta.type = APP_TYPE_DAEMON;

    app_contract_lifecycle_ctx_t ctx;
    app_contract_lifecycle_init(&ctx, &meta, 303);

    /* In installed state: not healthy (not running) */
    assert(app_contract_lifecycle_is_healthy(&ctx, 1000, 500) == false);

    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_STARTING);
    app_contract_lifecycle_transition(&ctx, APP_LIFECYCLE_RUNNING);

    /* Record heartbeat at 1000ms */
    app_contract_lifecycle_record_heartbeat(&ctx, 1000);

    /* Check health at 1300ms with 500ms timeout -> healthy (diff 300 <= 500) */
    assert(app_contract_lifecycle_is_healthy(&ctx, 1300, 500) == true);

    /* Check health at 1600ms with 500ms timeout -> unhealthy (diff 600 > 500) */
    assert(app_contract_lifecycle_is_healthy(&ctx, 1600, 500) == false);

    /* Refresh heartbeat at 1600ms */
    app_contract_lifecycle_record_heartbeat(&ctx, 1600);
    assert(app_contract_lifecycle_is_healthy(&ctx, 1650, 500) == true);

    printf("[test_app_contract] test_lifecycle_heartbeat_and_health passed.\n");
}

static void test_ipc_envelope_pack_and_validate(void) {
    printf("[test_app_contract] Running test_ipc_envelope_pack_and_validate...\n");

    app_ipc_envelope_t env;
    int rc = app_ipc_envelope_init(&env, "org.zefite.terminal", "org.zefite.compositor", 0x201, APP_IPC_FLAG_REQUEST);
    assert(rc == 0);
    assert(env.magic == APP_IPC_MAGIC);
    assert(env.protocol_version == APP_IPC_PROTOCOL_VERSION);
    assert(env.msg_id == 0x201);
    assert(env.flags == APP_IPC_FLAG_REQUEST);
    assert(strcmp(env.sender_id, "org.zefite.terminal") == 0);
    assert(strcmp(env.target_id, "org.zefite.compositor") == 0);

    /* Pack payload */
    const char *payload_text = "CREATE_WINDOW width=800 height=600";
    rc = app_ipc_envelope_pack(&env, payload_text, (uint32_t)(strlen(payload_text) + 1));
    assert(rc == 0);
    assert(env.payload_size == (strlen(payload_text) + 1));
    assert(strcmp((char *)env.payload, payload_text) == 0);

    /* Validate unmodified envelope */
    rc = app_ipc_envelope_validate(&env);
    assert(rc == 0);

    /* Tamper with payload byte -> checksum mismatch (-EILSEQ) */
    app_ipc_envelope_t tampered = env;
    tampered.payload[5] = 'X';
    rc = app_ipc_envelope_validate(&tampered);
    assert(rc == -EILSEQ);

    /* Tamper with magic -> -EBADMSG */
    tampered = env;
    tampered.magic = 0xDEADBEEF;
    rc = app_ipc_envelope_validate(&tampered);
    assert(rc == -EBADMSG);

    /* Tamper with protocol version -> -EPROTONOSUPPORT */
    tampered = env;
    tampered.protocol_version = 99;
    rc = app_ipc_envelope_validate(&tampered);
    assert(rc == -EPROTONOSUPPORT);

    /* Oversized payload -> -EMSGSIZE */
    rc = app_ipc_envelope_pack(&env, payload_text, APP_IPC_MAX_PAYLOAD + 10);
    assert(rc == -EMSGSIZE);

    printf("[test_app_contract] test_ipc_envelope_pack_and_validate passed.\n");
}

int main(void) {
    printf("[test_app_contract] Starting Phase A01 Native Application Contract Unit Tests...\n");

    test_version_init_and_parsing();
    test_version_comparison_and_compatibility();
    test_metadata_initialization_and_validation();
    test_lifecycle_state_transitions();
    test_lifecycle_process_exit_and_restart();
    test_lifecycle_heartbeat_and_health();
    test_ipc_envelope_pack_and_validate();

    printf("[test_app_contract] ALL 7 PHASE A01 NATIVE APP CONTRACT TESTS PASSED.\n");
    return 0;
}
