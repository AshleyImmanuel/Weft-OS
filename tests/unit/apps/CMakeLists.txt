# Applications & Packaging Subsystem Test Targets
add_executable(unit_tests_app_contract
    test_app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/video/app_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_app_contract PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_app_contract PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_app_contract COMMAND unit_tests_app_contract)

add_executable(unit_tests_cap_manifest
    test_cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_cap_manifest PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_cap_manifest PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_cap_manifest PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_cap_manifest COMMAND unit_tests_cap_manifest)

add_executable(unit_tests_pkg_signature
    test_pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_signature PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_signature PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_signature PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_signature COMMAND unit_tests_pkg_signature)

add_executable(unit_tests_pkg_repo
    test_pkg_repo.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_index.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_cache.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_repo PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_repo PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_repo PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_repo COMMAND unit_tests_pkg_repo)

add_executable(unit_tests_pkg_resolver
    test_pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_resolver PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_resolver PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_resolver PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_resolver COMMAND unit_tests_pkg_resolver)

add_executable(unit_tests_pkg_preview
    test_pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_preview PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_preview PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_preview PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_preview COMMAND unit_tests_pkg_preview)

add_executable(unit_tests_pkg_txn
    test_pkg_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_txn PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_txn PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_txn PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_txn COMMAND unit_tests_pkg_txn)

add_executable(unit_tests_pkg_remove
    test_pkg_remove.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn_remove.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_remove PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_remove PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_remove PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_remove COMMAND unit_tests_pkg_remove)

add_executable(unit_tests_pkg_update
    test_pkg_update.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_update.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_index.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_cache.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn_remove.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_update PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_update PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_update PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_update COMMAND unit_tests_pkg_update)

add_executable(unit_tests_app_sandbox
    test_app_sandbox.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_app_sandbox PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_app_sandbox PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_app_sandbox PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_app_sandbox COMMAND unit_tests_app_sandbox)

add_executable(unit_tests_cap_ui
    test_cap_ui.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_cap_ui PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_cap_ui PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_cap_ui PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_cap_ui COMMAND unit_tests_cap_ui)

add_executable(unit_tests_ai_broker
    test_ai_broker.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_ai_broker PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ai_broker PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_ai_broker PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_ai_broker COMMAND unit_tests_ai_broker)

add_executable(unit_tests_pkg_accounting
    test_pkg_accounting.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_accounting.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn_remove.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_index.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_cache.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pkg_accounting PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pkg_accounting PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_pkg_accounting PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_pkg_accounting COMMAND unit_tests_pkg_accounting)
