#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_account_ui] Running U02 account UI integration tests...\n");
    gp_test_init_kernel_env();

    surface_t surf;
    damage_region_t dmg;
    input_pipeline_t inp;
    compositor_t comp;
    lockscreen_t ls;
    assert(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    damage_region_init(&dmg);
    assert(input_pipeline_init(&inp, 800, 600) == 0);
    assert(compositor_init(&comp, &surf, &dmg, &inp) == 0);
    assert(lockscreen_init(&ls, &comp) == 0);
    assert(lockscreen_lock(&ls) == 0);

    gp_account_ui_t ui;
    assert(gp_account_ui_init(&ui, &ls) == 0);

    /* Unsupported biometric & weak password rejected */
    assert(gp_account_ui_create_user(&ui, &ls, "alice", "ZefitePass1!",
                                     GP_ACCOUNT_OPT_BIOMETRIC, NULL) == -EOPNOTSUPP);
    assert(gp_account_ui_create_user(&ui, &ls, "alice", "short",
                                     GP_ACCOUNT_OPT_STANDARD_PASS, NULL) == -EINVAL);

    /* Create standard GP user */
    uid_t alice_uid = 0;
    assert(gp_account_ui_create_user(&ui, &ls, "alice", "ZefitePass1!",
                                     GP_ACCOUNT_OPT_STANDARD_PASS | GP_ACCOUNT_OPT_ADMIN_ELEV,
                                     &alice_uid) == 0);
    assert(alice_uid >= UID_USER);

    /* Wrong password rejected, valid login unlocks lockscreen */
    assert(gp_account_ui_login(&ui, &ls, "alice", "WrongPass99") != 0);
    assert(lockscreen_is_locked(&ls) == true);
    assert(gp_account_ui_login(&ui, &ls, "alice", "ZefitePass1!") == 0);
    assert(ui.active_uid == alice_uid);
    assert(lockscreen_is_locked(&ls) == false);

    /* Change password & simulate OS restart: account & new credentials persist */
    assert(gp_account_ui_change_password(&ui, alice_uid, alice_uid, "UpdatedPass2!") == 0);
    assert(gp_account_ui_simulate_restart(&ui, &ls, &comp) == 0);
    assert(lockscreen_is_locked(&ls) == true);
    assert(gp_account_ui_login(&ui, &ls, "alice", "ZefitePass1!") != 0);
    assert(gp_account_ui_login(&ui, &ls, "alice", "UpdatedPass2!") == 0);

    lockscreen_destroy(&ls);
    compositor_destroy(&comp);
    surface_destroy(&surf);
    printf("[test_gp_account_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
