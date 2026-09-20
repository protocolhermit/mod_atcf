#ifndef MM_ATCF_UTIL_H
#define MM_ATCF_UTIL_H
#include <stddef.h>

/* Extract the user-part of a "sip:user@domain" (or "user@domain", or bare "user") URI
 * into buf, truncating to len. No FreeSWITCH dependency — pure string logic. */
void mm_atcf_uri_user(const char *uri, char *buf, size_t len);

/* True if configured_uri's user-part appears in callee_raw — the same recognition
 * technique mod_mmtel uses to match an incoming Request-URI against a configured
 * STN-SR/reverse-STN/E-STN-SR URI (mod_mmtel/src/mod_mmtel.c's trig[] loop). */
int mm_atcf_stn_sr_match(const char *configured_uri, const char *callee_raw);

/* Wrap a raw identity (bare user, user@host, or an already-schemed sip:/sips:/tel: URI)
 * into a URI. domain is appended only when raw is a bare user with no scheme and no '@'.
 * A bare tel: URI has no '@' either, so an existing scheme must be checked first --
 * otherwise "no '@'" is wrongly read as "bare user", producing "sip:tel:+1234@domain". */
void mm_atcf_wrap_identity_uri(const char *raw, const char *domain, char *out, size_t outlen);

#endif
