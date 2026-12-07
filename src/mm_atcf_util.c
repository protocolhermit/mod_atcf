/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * mod_atcf - IMS ATCF (Access Transfer Control Function) module for FreeSWITCH
 *
 * Copyright (C) 2026 Protocol Hermit <protocolhermit@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "mm_atcf_util.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

void mm_atcf_uri_user(const char *uri, char *buf, size_t len)
{
	const char *u = uri ? uri : "";
	char *at;
	size_t n;

	if (len == 0) return;
	if (!strncasecmp(u, "sip:", 4)) u += 4;
	else if (!strncasecmp(u, "sips:", 5)) u += 5;
	else if (!strncasecmp(u, "tel:", 4)) u += 4;

	n = strlen(u);
	if (n >= len) n = len - 1;
	memcpy(buf, u, n);
	buf[n] = '\0';

	if ((at = strchr(buf, '@'))) *at = '\0';
}

int mm_atcf_stn_sr_match(const char *configured_uri, const char *callee_raw)
{
	char cfg[128], callee[128];
	char *semi;

	if (!configured_uri || !*configured_uri || !callee_raw || !*callee_raw) return 0;
	mm_atcf_uri_user(configured_uri, cfg, sizeof(cfg));
	mm_atcf_uri_user(callee_raw, callee, sizeof(callee));
	if ((semi = strchr(cfg, ';'))) *semi = '\0';
	if ((semi = strchr(callee, ';'))) *semi = '\0';
	if (!*cfg) return 0;
	/* Whole-user comparison, not substring: a dialed number that merely contains the
	 * STN-SR digits must never be read as a handover request. */
	return strcasecmp(cfg, callee) == 0;
}

int mm_atcf_dial_safe(const char *s)
{
	if (!s) return 1;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("+*#_.-", *s)) return 0;
	return 1;
}

void mm_atcf_e164_normalize(const char *raw, char *out, size_t len)
{
	const char *p = raw ? raw : "", *q;
	char digits[64];
	size_t dn = 0;
	int plus = 0;

	if (len == 0) return;
	if (*p == '+') { plus = 1; p++; }
	/* Only a phone-number-shaped user (digits plus ' ', '-', '(', ')', '.') is normalized.
	 * Anything else ("bob5", "alice5") passes through verbatim: stripping to digits would
	 * collapse distinct identities onto one anchor/policy key. */
	for (q = p; *q; q++) {
		if (isdigit((unsigned char)*q)) {
			if (dn >= sizeof(digits) - 1) { dn = 0; break; }
			digits[dn++] = *q;
		} else if (!strchr(" -().", *q)) {
			dn = 0;
			break;
		}
	}
	digits[dn] = '\0';

	if (dn == 0) { snprintf(out, len, "%s", raw ? raw : ""); return; }

	if (!plus && dn > 2 && digits[0] == '0' && digits[1] == '0') {
		plus = 1;
		memmove(digits, digits + 2, dn - 2 + 1);
	}
	snprintf(out, len, "%s%s", plus ? "+" : "", digits);
}

void mm_atcf_wrap_identity_uri(const char *raw, const char *domain, char *out, size_t outlen)
{
	if (!strncasecmp(raw, "sip:", 4) || !strncasecmp(raw, "sips:", 5) || !strncasecmp(raw, "tel:", 4))
		snprintf(out, outlen, "%s", raw);
	else if (strchr(raw, '@'))
		snprintf(out, outlen, "sip:%s", raw);
	else
		snprintf(out, outlen, "sip:%s@%s", raw, domain);
}
