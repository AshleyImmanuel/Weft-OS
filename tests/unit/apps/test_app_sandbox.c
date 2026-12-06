#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/app_sandbox.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static void test_explicit_grants_attenuation_revocation_and_escapes(void) {
    printf("[test_app_sandbox] Running test_explicit_grants_attenuation_revocation_and_escapes...\n");

    cap_manifest_t m;
    assert(cap_manifest_init_defaults(&m, "org.zefite.notes", "Notes", "org.zefite.official") == 0);
    m.permissions.scopes = CAP_PERM_FILESYSTEM | CAP_PERM_DEVICE | CAP_PERM_NETWORK;
    m.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    strncpy(m.permissions.fs_read_paths, "/etc/zefite:/usr/share/notes",
            sizeof(m.permissions.fs_read_paths) - 1);
    strncpy(m.permissions.fs_write_paths, "/var/lib/notes",
            sizeof(m.permissions.fs_write_paths) - 1);

    app_sandbox_ctx_t *ctx = (app_sandbox_ctx_t *)calloc(1, sizeof(app_sandbox_ctx_t));
    assert(ctx != NULL);
    assert(app_sandbox_create(ctx, 101, &m) == 0);

    handle_t h_dev = INVALID_HANDLE;
    handle_t h_net = INVALID_HANDLE;
    assert(app_sandbox_grant_explicit(ctx, APP_SANDBOX_DEVICE, "/dev/audio0",
                                      CAP_RIGHT_READ | CAP_RIGHT_WRITE, &h_dev) == 0);
    assert(app_sandbox_grant_explicit(ctx, APP_SANDBOX_NET, "api.zefite.org:443",
                                      CAP_RIGHT_READ | CAP_RIGHT_WRITE, &h_net) == 0);

    /* Manifest forbids IPC scope and EXEC right */
    assert(app_sandbox_grant_explicit(ctx, APP_SANDBOX_IPC, "kernel.admin",
                                      CAP_RIGHT_READ, NULL) == -EPERM);
    assert(app_sandbox_grant_explicit(ctx, APP_SANDBOX_FS, "/bin/sh",
                                      CAP_RIGHT_EXEC, NULL) == -EPERM);

    assert(app_sandbox_seal(ctx) == 0);
    /* Sealed sandbox refuses new grants */
    assert(app_sandbox_grant_explicit(ctx, APP_SANDBOX_FS, "/tmp/new", CAP_RIGHT_READ, NULL) == -EPERM);

    /* 1. Allowed FS read & write within boundaries */
    handle_t h_out = INVALID_HANDLE;
    assert(app_sandbox_broker_fs(ctx, "/etc/zefite/theme.conf", CAP_RIGHT_READ, &h_out) == 0);
    assert(h_out != INVALID_HANDLE);
    assert(app_sandbox_broker_fs(ctx, "/var/lib/notes/doc1.txt",
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE, NULL) == 0);

    /* 2. Denied ungranted read/write escalation and ungranted paths */
    assert(app_sandbox_broker_fs(ctx, "/etc/zefite/theme.conf", CAP_RIGHT_WRITE, NULL) == -EACCES);
    assert(app_sandbox_broker_fs(ctx, "/etc/shadow", CAP_RIGHT_READ, NULL) == -EACCES);
    /* Prefix spoofing must fail: /var/lib/notes_evil is NOT inside /var/lib/notes */
    assert(app_sandbox_broker_fs(ctx, "/var/lib/notes_evil/secret", CAP_RIGHT_READ, NULL) == -EACCES);

    /* 3. Escape attempts blocked immediately */
    assert(app_sandbox_broker_fs(ctx, "/var/lib/notes/../shadow", CAP_RIGHT_READ, NULL) == -EPERM);
    assert(app_sandbox_broker_fs(ctx, "relative/path", CAP_RIGHT_READ, NULL) == -EPERM);
    assert(app_sandbox_broker_fs(ctx, "/var/lib//notes/a", CAP_RIGHT_READ, NULL) == -EPERM);
    assert(app_sandbox_broker_device(ctx, "/etc/passwd", CAP_RIGHT_READ, NULL) == -EPERM);
    assert(app_sandbox_broker_raw_kernel_addr(ctx, 0xFFFFFFFF80000000ULL) == -EPERM);
    assert(ctx->escape_attempt_count == 5);

    /* 4. Device and Network allowed grants, then attenuation and revocation */
    assert(app_sandbox_broker_device(ctx, "/dev/audio0", CAP_RIGHT_WRITE, NULL) == 0);
    assert(app_sandbox_broker_device(ctx, "/dev/sda", CAP_RIGHT_READ, NULL) == -EACCES);
    assert(app_sandbox_broker_network(ctx, "api.zefite.org:443", CAP_RIGHT_READ, NULL) == 0);
    assert(app_sandbox_broker_network(ctx, "127.0.0.1:22", CAP_RIGHT_WRITE, NULL) == -EACCES);

    /* Attenuate write right on device handle -> write fails, read still passes */
    assert(app_sandbox_attenuate(ctx, h_dev, CAP_RIGHT_WRITE) == 0);
    assert(app_sandbox_broker_device(ctx, "/dev/audio0", CAP_RIGHT_WRITE, NULL) == -EACCES);
    assert(app_sandbox_broker_device(ctx, "/dev/audio0", CAP_RIGHT_READ, NULL) == 0);

    /* Revoke network handle -> immediate denial */
    assert(app_sandbox_revoke(ctx, h_net) == 0);
    assert(app_sandbox_broker_network(ctx, "api.zefite.org:443", CAP_RIGHT_READ, NULL) == -EACCES);

    assert(app_sandbox_destroy(ctx) == 0);
    free(ctx);
    printf("[test_app_sandbox] PASS: test_explicit_grants_attenuation_revocation_and_escapes\n");
}

int main(void) {
    test_explicit_grants_attenuation_revocation_and_escapes();
    printf("[test_app_sandbox] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
