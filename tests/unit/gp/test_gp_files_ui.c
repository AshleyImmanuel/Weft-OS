#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_files_ui] Running U07 file workflows & permission prompts tests...\n");
    gp_test_init_kernel_env();

    gp_files_ui_t *ui = (gp_files_ui_t *)calloc(1, sizeof(gp_files_ui_t));
    assert(ui != NULL);
    assert(gp_files_ui_init(ui, "alice") == 0);

    const char *doc1 = "Hello Zefite GP Docs";
    assert(gp_files_ui_create_write(ui, "/home/alice/notes.txt", doc1, strlen(doc1), false) == 0);
    assert(ui->file_count == 1 && ui->fm.entry_count == 1);

    /* Read back */
    char read_buf[64];
    size_t read_len = 0;
    assert(gp_files_ui_read(ui, "/home/alice/notes.txt", read_buf, sizeof(read_buf), &read_len) == 0);
    assert(read_len == strlen(doc1) && memcmp(read_buf, doc1, read_len) == 0);

    /* Overwrite & delete blocked without prompt confirmation */
    assert(gp_files_ui_create_write(ui, "/home/alice/notes.txt", "overwrite", 9, false) == -EACCES);
    assert(gp_files_ui_delete(ui, "/home/alice/notes.txt", false) == -EACCES);

    /* Escape outside user home blocked */
    assert(gp_files_ui_create_write(ui, "/etc/passwd", "x", 1, true) == -EACCES);
    assert(gp_files_ui_create_write(ui, "/home/alice/../etc/shadow", "x", 1, true) == -EPERM);

    /* Move & confirmed delete succeed cleanly */
    assert(gp_files_ui_move(ui, "/home/alice/notes.txt", "/home/alice/archive.txt", false) == 0);
    assert(gp_files_ui_read(ui, "/home/alice/notes.txt", read_buf, sizeof(read_buf), &read_len) == -ENOENT);
    assert(gp_files_ui_read(ui, "/home/alice/archive.txt", read_buf, sizeof(read_buf), &read_len) == 0);
    assert(gp_files_ui_total_user_bytes(ui) == strlen(doc1));

    assert(gp_files_ui_delete(ui, "/home/alice/archive.txt", true) == 0);
    assert(ui->file_count == 0 && gp_files_ui_total_user_bytes(ui) == 0);

    app_sandbox_destroy(&ui->sandbox);
    free(ui);
    printf("[test_gp_files_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
