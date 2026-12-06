#ifndef ZEFITE_APPS_PKG_TXN_INTERNAL_H
#define ZEFITE_APPS_PKG_TXN_INTERNAL_H

#include "zefite/apps/pkg_txn.h"
#include "cap_manifest_internal.h"

void pkg_txn_seal_journal(pkg_txn_journal_t *j, pkg_txn_state_t new_state);
pkg_txn_file_slot_t *pkg_txn_find_file_slot_mut(pkg_txn_file_slot_t *slots, size_t cap, const char *path);
pkg_txn_service_slot_t *pkg_txn_find_service_slot_mut(pkg_txn_service_slot_t *slots, size_t cap, const char *svc_name);
int pkg_txn_snapshot_backup_file_if_exists(pkg_txn_store_t *store, const char *path);
void pkg_txn_rollback_journal_locked(pkg_txn_store_t *store);
int pkg_txn_abort_or_rollback(pkg_txn_store_t *store,
                              pkg_txn_result_t *res,
                              int err,
                              bool auto_recover,
                              const char *field,
                              const char *detail);

#endif /* ZEFITE_APPS_PKG_TXN_INTERNAL_H */
