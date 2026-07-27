#include "mm_atcf_util.h"
#include <string.h>
#include <strings.h>

void mm_atcf_uri_user(const char *uri, char *buf, size_t len)
{
	const char *u = uri ? uri : "";
	char *at;
	size_t n;

	if (len == 0) return;
	if (!strncasecmp(u, "sip:", 4)) u += 4;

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
