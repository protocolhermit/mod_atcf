#include "mm_atcf_util.h"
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
	char user[128];

	if (!configured_uri || !*configured_uri || !callee_raw || !*callee_raw) return 0;
	mm_atcf_uri_user(configured_uri, user, sizeof(user));
	if (!*user) return 0;
	return strstr(callee_raw, user) != NULL;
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
