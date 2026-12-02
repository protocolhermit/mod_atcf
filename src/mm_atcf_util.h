#ifndef MM_ATCF_UTIL_H
#define MM_ATCF_UTIL_H
#include <stddef.h>

/* Extract the user-part of a "sip:user@domain" (or "user@domain", or bare "user") URI
 * into buf, truncating to len. No FreeSWITCH dependency — pure string logic. */
void mm_atcf_uri_user(const char *uri, char *buf, size_t len);

/* True if configured_uri's user-part equals callee_raw's user-part (case-insensitive,
 * ";params" ignored). callee_raw may be a bare number or a full URI. Exact match, not
 * substring -- a number merely containing the STN-SR digits is NOT a handover request. */
int mm_atcf_stn_sr_match(const char *configured_uri, const char *callee_raw);

/* Wrap a raw identity (bare user, user@host, or an already-schemed sip:/sips:/tel: URI)
 * into a URI. domain is appended only when raw is a bare user with no scheme and no '@'.
 * A bare tel: URI has no '@' either, so an existing scheme must be checked first --
 * otherwise "no '@'" is wrongly read as "bare user", producing "sip:tel:+1234@domain". */
void mm_atcf_wrap_identity_uri(const char *raw, const char *domain, char *out, size_t outlen);

/* 1 if s is safe to splice into a FreeSWITCH dial string / originate variable block
 * (only [A-Za-z0-9+*#_.-]); 0 if it holds ',', '}', ']', '=', '/', ':', whitespace, etc.
 * NULL and "" are safe. */
int mm_atcf_dial_safe(const char *s);

/* Normalize a phone-number user-part to E.164 ("+<digits>") so two PAI captures of the
 * same subscriber that differ only in punctuation (spaces/dashes/parens) or an "00"
 * international prefix hash to the same anchor-table key. Strips all non-digit chars,
 * keeps a leading '+' (or promotes a leading "00" to one). Input that is
 * not purely number-shaped (e.g. "anonymous", "bob5") passes through unchanged so distinct
 * identities never collapse onto one key. */
void mm_atcf_e164_normalize(const char *raw, char *out, size_t len);

#endif
