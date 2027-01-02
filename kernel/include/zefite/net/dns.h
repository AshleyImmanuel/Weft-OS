#ifndef ZEFITE_NET_DNS_H
#define ZEFITE_NET_DNS_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"

/* RFC 1035 Domain Name System Constants */
#define DNS_PORT                     53
#define DNS_MAX_HOSTNAME_LEN        255
#define DNS_MAX_LABEL_LEN            63
#define DNS_CACHE_CAPACITY           32
#define DNS_DEFAULT_TTL             300
#define DNS_MAX_COMPRESSION_DEPTH     8
#define DNS_DEFAULT_TIMEOUT_MS     5000U
#define DNS_DEFAULT_MAX_ITERS   1000000U

/* DNS Resource Record Types */
#define DNS_TYPE_A                    1   /* IPv4 host address */
#define DNS_TYPE_NS                   2   /* Authoritative name server */
#define DNS_TYPE_CNAME                5   /* Canonical name for an alias */
#define DNS_TYPE_PTR                 12   /* Domain name pointer */
#define DNS_TYPE_MX                  15   /* Mail exchange */
#define DNS_TYPE_TXT                 16   /* Text strings */

/* DNS Classes */
#define DNS_CLASS_IN                  1   /* Internet class */

/* RFC 1035 Header Flags & Code Masks (16-bit big-endian) */
#define DNS_FLAG_QR              0x8000U  /* 0 = Query, 1 = Response */
#define DNS_FLAG_OPCODE_QUERY    0x0000U  /* Standard query */
#define DNS_FLAG_AA              0x0400U  /* Authoritative Answer */
#define DNS_FLAG_TC              0x0200U  /* TrunCation flag */
#define DNS_FLAG_RD              0x0100U  /* Recursion Desired */
#define DNS_FLAG_RA              0x0080U  /* Recursion Available */
#define DNS_RCODE_MASK           0x000FU  /* Response code mask */

/* DNS Response Codes (RCODE) */
#define DNS_RCODE_OK                  0   /* No error condition */
#define DNS_RCODE_FORMAT_ERROR        1   /* Format error */
#define DNS_RCODE_SERVER_FAILURE      2   /* Server failure */
#define DNS_RCODE_NXDOMAIN            3   /* Name Error (meaning domain does not exist) */
#define DNS_RCODE_NOT_IMPLEMENTED     4   /* Not implemented */
#define DNS_RCODE_REFUSED             5   /* Refused */

/* Packed 12-Byte RFC 1035 DNS Header Structure */
#pragma pack(push, 1)
typedef struct dns_header {
    uint16_t id;                          /* Transaction Identification (big-endian) */
    uint16_t flags;                       /* Flags and code bitfields (big-endian) */
    uint16_t qdcount;                     /* Number of question entries (big-endian) */
    uint16_t ancount;                     /* Number of resource records in answer (big-endian) */
    uint16_t nscount;                     /* Number of name server resource records (big-endian) */
    uint16_t arcount;                     /* Number of additional records (big-endian) */
} dns_header_t;
#pragma pack(pop)

/* In-Memory DNS Cache Entry */
typedef struct dns_cache_entry {
    char     hostname[DNS_MAX_HOSTNAME_LEN];
    uint32_t ip;                          /* IPv4 Address in network wire byte order */
    uint32_t ttl_secs;
    uint64_t expires_ms;
    bool     active;
    uint64_t hits;
} dns_cache_entry_t;

/* Thread-Safe Bounded DNS Cache */
typedef struct dns_cache {
    dns_cache_entry_t entries[DNS_CACHE_CAPACITY];
    size_t            count;
    spinlock_t        lock;
    uint64_t          queries;
    uint64_t          hits;
    uint64_t          misses;
    uint64_t          evictions;
} dns_cache_t;

/* DNS Stub Resolver State */
typedef struct dns_resolver {
    uint32_t    primary_server;           /* Primary nameserver IPv4 address */
    uint32_t    secondary_server;         /* Secondary nameserver IPv4 address */
    uint16_t    next_xid;                 /* Monotonic transaction ID counter */
    dns_cache_t cache;
    spinlock_t  lock;
} dns_resolver_t;

/* Name Encoding & Compression Utilities */
int dns_encode_qname(const char* hostname, uint8_t* out_buf, size_t max_len, size_t* out_len);
int dns_decode_qname(const uint8_t* packet, size_t packet_len, size_t* offset, char* out_name, size_t max_name_len);

/* Query Construction & Response Parsing */
int dns_build_query(uint16_t xid, const char* hostname, uint16_t qtype, void* out_buf, size_t max_len, size_t* out_len);
int dns_parse_response(const void* buf, size_t len, uint16_t expected_xid, uint32_t* out_ip, uint32_t* out_ttl);

/* Cache Management APIs */
void dns_cache_init(dns_cache_t* cache);
int  dns_cache_insert(dns_cache_t* cache, const char* hostname, uint32_t ip, uint32_t ttl_secs);
int  dns_cache_lookup(dns_cache_t* cache, const char* hostname, uint32_t* out_ip);
void dns_cache_flush(dns_cache_t* cache);

typedef void (*dns_resolver_poll_fn)(void* poll_ctx);

/* Stub Resolver Management APIs */
void dns_resolver_init(dns_resolver_t* res);
void dns_resolver_set_servers(dns_resolver_t* res, uint32_t primary, uint32_t secondary);
int  dns_resolver_lookup(dns_resolver_t* res, const char* hostname, uint32_t* out_ip);
/* Cache-first DNS A lookup using UDP + caller poll callback for RX pumping. */
int  dns_resolver_lookup_polled(dns_resolver_t* res,
                                const char* hostname,
                                uint32_t timeout_ms,
                                uint32_t max_iters,
                                dns_resolver_poll_fn poll_fn,
                                void* poll_ctx,
                                uint32_t* out_ip);

/* Global Singleton Accessor */
dns_resolver_t* dns_get_default_resolver(void);

#endif /* ZEFITE_NET_DNS_H */
