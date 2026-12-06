#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_signature.h"

static void hex_to_bytes(const char *hex, uint8_t *out, size_t expected_len) {
    assert(strlen(hex) == expected_len * 2);
    for (size_t i = 0; i < expected_len; i++) {
        unsigned int byte = 0;
        assert(sscanf(hex + (i * 2), "%2x", &byte) == 1);
        out[i] = (uint8_t)byte;
    }
}

static void test_rfc4231_hmac_sha256(void) {
    printf("[test_pkg_signature] Running test_rfc4231_hmac_sha256...\n");

    /* RFC 4231 Test Case 1 */
    uint8_t key1[20];
    memset(key1, 0x0b, sizeof(key1));
    const char *msg1 = "Hi There";
    uint8_t expected1[SHA256_DIGEST_SIZE];
    hex_to_bytes("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
                 expected1, sizeof(expected1));

    uint8_t mac[SHA256_DIGEST_SIZE];
    hmac_sha256(key1, sizeof(key1), msg1, strlen(msg1), mac);
    assert(crypto_ct_equal(mac, expected1, sizeof(mac)));

    /* RFC 4231 Test Case 2 */
    const uint8_t key2[] = { 'J', 'e', 'f', 'e' };
    const char *msg2 = "what do ya want for nothing?";
    uint8_t expected2[SHA256_DIGEST_SIZE];
    hex_to_bytes("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
                 expected2, sizeof(expected2));

    hmac_sha256(key2, sizeof(key2), msg2, strlen(msg2), mac);
    assert(crypto_ct_equal(mac, expected2, sizeof(mac)));

    /* Tampered message changes MAC */
    hmac_sha256(key2, sizeof(key2), "what do ya want for nothing!", strlen(msg2), mac);
    assert(!crypto_ct_equal(mac, expected2, sizeof(mac)));

    printf("[test_pkg_signature] test_rfc4231_hmac_sha256 passed.\n");
}

static void run_rfc8032_vector(const char *seed_hex,
                               const char *pk_hex,
                               const uint8_t *msg,
                               size_t msg_len,
                               const char *sig_hex) {
    uint8_t seed[ED25519_SEED_SIZE];
    uint8_t expected_pk[ED25519_PUBLIC_KEY_SIZE];
    uint8_t expected_sig[ED25519_SIGNATURE_SIZE];
    uint8_t actual_pk[ED25519_PUBLIC_KEY_SIZE];
    uint8_t actual_sig[ED25519_SIGNATURE_SIZE];

    hex_to_bytes(seed_hex, seed, sizeof(seed));
    hex_to_bytes(pk_hex, expected_pk, sizeof(expected_pk));
    hex_to_bytes(sig_hex, expected_sig, sizeof(expected_sig));

    ed25519_public_key(seed, actual_pk);
    assert(crypto_ct_equal(actual_pk, expected_pk, sizeof(actual_pk)));

    ed25519_sign(msg, msg_len, seed, actual_pk, actual_sig);
    assert(crypto_ct_equal(actual_sig, expected_sig, sizeof(actual_sig)));

    assert(ed25519_verify(actual_sig, msg, msg_len, actual_pk) == true);

    /* Bit flip in signature must fail */
    actual_sig[63] ^= 0x01;
    assert(ed25519_verify(actual_sig, msg, msg_len, actual_pk) == false);
    actual_sig[63] ^= 0x01;

    /* Non-canonical S >= L malleability check (set high bit of S) */
    actual_sig[63] |= 0x80;
    assert(ed25519_verify(actual_sig, msg, msg_len, actual_pk) == false);
}

static void test_rfc8032_ed25519_vectors(void) {
    printf("[test_pkg_signature] Running test_rfc8032_ed25519_vectors...\n");

    /* RFC 8032 Section 7.1 TEST 1 (empty message) */
    run_rfc8032_vector(
        "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
        (const uint8_t *)"",
        0,
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
        "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");

    /* RFC 8032 Section 7.1 TEST 2 (1-byte message 0x72) */
    const uint8_t msg2[] = { 0x72 };
    run_rfc8032_vector(
        "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
        msg2,
        sizeof(msg2),
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
        "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");

    /* RFC 8032 Section 7.1 TEST 3 (2-byte message 0xaf82) */
    const uint8_t msg3[] = { 0xaf, 0x82 };
    run_rfc8032_vector(
        "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
        "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
        msg3,
        sizeof(msg3),
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
        "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a");

    printf("[test_pkg_signature] test_rfc8032_ed25519_vectors passed.\n");
}

static void build_test_manifest(cap_manifest_t *m, const uint8_t *payload, size_t payload_len) {
    assert(cap_manifest_init_defaults(m,
                                      "org.zefite.opt.devtools",
                                      "Developer Tools Pack",
                                      "org.zefite.official") == 0);
    m->pack_class = CAP_PACK_OPTIONAL;
    m->installed_size_bytes = 4096;
    m->download_size_bytes = 2048;

    uint8_t file_hash[SHA256_DIGEST_SIZE];
    sha256_hash(payload, payload_len, file_hash);
    assert(cap_manifest_add_file(m, "/usr/bin/zefite-scan", CAP_FILE_BINARY,
                                 (uint64_t)payload_len, 0755, file_hash, false) == 0);
}

static void test_trust_store_and_manifest_signatures(void) {
    printf("[test_pkg_signature] Running test_trust_store_and_manifest_signatures...\n");

    uint8_t pub_seed[ED25519_SEED_SIZE];
    uint8_t pub_pk[ED25519_PUBLIC_KEY_SIZE];
    hex_to_bytes("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
                 pub_seed, sizeof(pub_seed));
    ed25519_public_key(pub_seed, pub_pk);

    uint8_t repo_seed[ED25519_SEED_SIZE];
    uint8_t repo_pk[ED25519_PUBLIC_KEY_SIZE];
    hex_to_bytes("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
                 repo_seed, sizeof(repo_seed));
    ed25519_public_key(repo_seed, repo_pk);

    pkg_trust_store_t store;
    assert(pkg_trust_store_init(&store) == 0);

    /* Invalid key additions fail closed */
    uint8_t zero_pk[ED25519_PUBLIC_KEY_SIZE] = { 0 };
    assert(pkg_trust_store_add_key(&store, "org.zefite.official", "k1",
                                   PKG_KEY_ROLE_PUBLISHER, zero_pk, 1000, 2000) == -EINVAL);
    assert(pkg_trust_store_add_key(&store, "org.zefite.official", "k1",
                                   PKG_KEY_ROLE_PUBLISHER, pub_pk, 2000, 1000) == -EINVAL);

    /* Add valid publisher and repo metadata keys */
    assert(pkg_trust_store_add_key(&store, "org.zefite.official", "pub-2026-01",
                                   PKG_KEY_ROLE_PUBLISHER, pub_pk, 1700000000ULL, 1800000000ULL) == 0);
    assert(pkg_trust_store_add_key(&store, "org.zefite.official", "pub-2026-01",
                                   PKG_KEY_ROLE_PUBLISHER, pub_pk, 1700000000ULL, 1800000000ULL) == -EEXIST);
    assert(pkg_trust_store_add_key(&store, "org.zefite.official", "repo-2026-01",
                                   PKG_KEY_ROLE_REPO_META, repo_pk, 1700000000ULL, 1800000000ULL) == 0);

    /* Valid manifest + payload verification */
    const char *payload = "ZEFITE_ELF_EXECUTABLE_PAYLOAD_V1";
    cap_manifest_t m;
    build_test_manifest(&m, (const uint8_t *)payload, strlen(payload));
    assert(pkg_sig_sign_manifest(&m, pub_seed, pub_pk, "pub-2026-01", 1750000000ULL) == 0);

    cap_manifest_validation_result_t diag;
    assert(pkg_sig_verify_manifest(&store, &m, 1750000100ULL, &diag) == 0);
    assert(pkg_sig_verify_file_payload(&m.files[0], payload, strlen(payload)) == 0);

    /* Tampered payload fails */
    const char *evil_payload = "ZEFITE_ELF_EXECUTABLE_PAYLOAD_V2";
    assert(pkg_sig_verify_file_payload(&m.files[0], evil_payload, strlen(evil_payload)) == -EILSEQ);
    assert(pkg_sig_verify_file_payload(&m.files[0], payload, strlen(payload) - 1) == -EBADMSG);

    /* Tampered manifest field without re-signing fails digest check */
    cap_manifest_t tampered = m;
    tampered.installed_size_bytes = 8192;
    assert(pkg_sig_verify_manifest(&store, &tampered, 1750000100ULL, &diag) == -EBADMSG);

    /* Tampered manifest field with re-computed digest but stale signature fails Ed25519 check */
    assert(cap_manifest_seal_digest(&tampered) == 0);
    assert(pkg_sig_verify_manifest(&store, &tampered, 1750000100ULL, &diag) == -EACCES);

    /* Wrong signature bit flip fails */
    tampered = m;
    tampered.signature.signature[0] ^= 0xFF;
    assert(pkg_sig_verify_manifest(&store, &tampered, 1750000100ULL, &diag) == -EACCES);

    /* Role separation: repo-metadata key cannot verify a capability manifest */
    tampered = m;
    assert(pkg_sig_sign_manifest(&tampered, repo_seed, repo_pk, "repo-2026-01", 1750000000ULL) == 0);
    assert(pkg_sig_verify_manifest(&store, &tampered, 1750000100ULL, &diag) == -EPERM);

    /* Expired key rejected */
    assert(pkg_sig_verify_manifest(&store, &m, 1900000000ULL, &diag) == -ETIMEDOUT);

    /* Untrusted key ID rejected */
    tampered = m;
    assert(pkg_sig_sign_manifest(&tampered, pub_seed, pub_pk, "unknown-key", 1750000000ULL) == 0);
    assert(pkg_sig_verify_manifest(&store, &tampered, 1750000100ULL, &diag) == -EACCES);

    /* Key revocation invalidates previously valid signature */
    assert(pkg_trust_store_revoke_key(&store, "org.zefite.official", "pub-2026-01",
                                      "Key rotated due to test audit") == 0);
    assert(pkg_sig_verify_manifest(&store, &m, 1750000100ULL, &diag) == -EACCES);

    printf("[test_pkg_signature] test_trust_store_and_manifest_signatures passed.\n");
}

static void test_repo_metadata_and_anti_rollback(void) {
    printf("[test_pkg_signature] Running test_repo_metadata_and_anti_rollback...\n");

    uint8_t repo_seed[ED25519_SEED_SIZE];
    uint8_t repo_pk[ED25519_PUBLIC_KEY_SIZE];
    hex_to_bytes("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
                 repo_seed, sizeof(repo_seed));
    ed25519_public_key(repo_seed, repo_pk);

    pkg_trust_store_t store;
    assert(pkg_trust_store_init(&store) == 0);
    assert(pkg_trust_store_add_key(&store, "org.zefite.official", "repo-key-1",
                                   PKG_KEY_ROLE_REPO_META, repo_pk, 1700000000ULL, 1800000000ULL) == 0);

    pkg_repo_metadata_t repo;
    assert(pkg_repo_meta_init(&repo, "org.zefite.repo.stable", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE,
                              10, 1750000000ULL, 1755000000ULL) == 0);
    repo.package_count = 42;
    sha256_hash("repo-index-v10", 14, repo.index_sha256);
    assert(pkg_repo_meta_sign(&repo, repo_seed, repo_pk, "repo-key-1") == 0);

    cap_manifest_validation_result_t diag;
    assert(pkg_repo_meta_verify(&store, &repo, 1750001000ULL, true, &diag) == 0);
    assert(pkg_trust_store_commit_repo_serial(&store, repo.serial) == 0);

    /* Expired repository metadata rejected */
    assert(pkg_repo_meta_verify(&store, &repo, 1760000000ULL, true, &diag) == -ETIMEDOUT);

    /* Anti-rollback: older signed metadata (serial 9 < 10) rejected */
    pkg_repo_metadata_t old_repo = repo;
    old_repo.serial = 9;
    assert(pkg_repo_meta_sign(&old_repo, repo_seed, repo_pk, "repo-key-1") == 0);
    assert(pkg_repo_meta_verify(&store, &old_repo, 1750001000ULL, true, &diag) == -EPERM);

    /* Tampered index digest rejected */
    pkg_repo_metadata_t tampered = repo;
    tampered.index_sha256[0] ^= 0x55;
    assert(pkg_repo_meta_verify(&store, &tampered, 1750001000ULL, true, &diag) == -EACCES);

    /* Unsafe URL scheme rejected */
    tampered = repo;
    strncpy(tampered.repo_url, "http://insecure.example/repo", sizeof(tampered.repo_url));
    assert(pkg_repo_meta_sign(&tampered, repo_seed, repo_pk, "repo-key-1") == 0);
    assert(pkg_repo_meta_verify(&store, &tampered, 1750001000ULL, true, &diag) == -EINVAL);

    /* Domain separation check: signing repo digest with manifest domain fails repo verify */
    uint8_t digest[SHA256_DIGEST_SIZE];
    assert(pkg_repo_meta_compute_digest(&repo, digest) == 0);
    uint8_t wrong_domain_msg[PKG_SIG_DOMAIN_LEN + SHA256_DIGEST_SIZE];
    memcpy(wrong_domain_msg, PKG_SIG_DOMAIN_MANIFEST, PKG_SIG_DOMAIN_LEN);
    memcpy(wrong_domain_msg + PKG_SIG_DOMAIN_LEN, digest, SHA256_DIGEST_SIZE);
    tampered = repo;
    ed25519_sign(wrong_domain_msg, sizeof(wrong_domain_msg), repo_seed, repo_pk, tampered.signature);
    assert(pkg_repo_meta_verify(&store, &tampered, 1750001000ULL, true, &diag) == -EACCES);

    printf("[test_pkg_signature] test_repo_metadata_and_anti_rollback passed.\n");
}

int main(void) {
    printf("[test_pkg_signature] Starting Phase A03 Package Signature Unit Tests...\n");

    test_rfc4231_hmac_sha256();
    test_rfc8032_ed25519_vectors();
    test_trust_store_and_manifest_signatures();
    test_repo_metadata_and_anti_rollback();

    printf("[test_pkg_signature] ALL 4 PHASE A03 PACKAGE SIGNATURE SUITES PASSED.\n");
    return 0;
}
