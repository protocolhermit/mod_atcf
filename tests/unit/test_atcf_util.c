#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src/mm_atcf_util.h"

int main(void)
{
	char buf[128];

	mm_atcf_uri_user("sip:+99ATCFSR@atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	mm_atcf_uri_user("+99ATCFSR@atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	mm_atcf_uri_user("sip:noat", buf, sizeof(buf));
	assert(!strcmp(buf, "noat"));

	mm_atcf_uri_user("tel:+99ATCFSR", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	mm_atcf_uri_user("sips:+99ATCFSR@atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	assert(mm_atcf_stn_sr_match("tel:+99ATCFSR", "+99ATCFSR") == 1);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "+99ATCFSR") == 1);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "sip:+99ATCFSR@127.0.0.1:5180") == 1);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "+911140445020") == 0);
	assert(mm_atcf_stn_sr_match("", "+99ATCFSR") == 0);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "") == 0);

	mm_atcf_wrap_identity_uri("+911140445001", "atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "sip:+911140445001@atcf.test"));

	mm_atcf_wrap_identity_uri("tel:+911140445001", "atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "tel:+911140445001"));

	mm_atcf_wrap_identity_uri("sip:+911140445001@atcf.test", "atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "sip:+911140445001@atcf.test"));

	mm_atcf_e164_normalize("+91 11-4044-5001", buf, sizeof(buf));
	assert(!strcmp(buf, "+911140445001"));

	mm_atcf_e164_normalize("0091 11 4044 5001", buf, sizeof(buf));
	assert(!strcmp(buf, "+911140445001"));

	mm_atcf_e164_normalize("911140445001", buf, sizeof(buf));
	assert(!strcmp(buf, "911140445001"));

	mm_atcf_e164_normalize("anonymous", buf, sizeof(buf));
	assert(!strcmp(buf, "anonymous"));

	/* STN-SR: exact user match only; substring look-alikes must not match */
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "00+99ATCFSR") == 0);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "+99ATCFSR1") == 0);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "sip:x+99ATCFSR@h") == 0);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "+99atcfsr") == 1);

	/* alphanumeric identities must not collapse to their digits */
	mm_atcf_e164_normalize("bob5", buf, sizeof(buf));
	assert(!strcmp(buf, "bob5"));
	mm_atcf_e164_normalize("alice5", buf, sizeof(buf));
	assert(!strcmp(buf, "alice5"));
	mm_atcf_e164_normalize("+91 (11) 4044.5001", buf, sizeof(buf));
	assert(!strcmp(buf, "+911140445001"));

	/* dial-string safety */
	assert(mm_atcf_dial_safe("+911140445001"));
	assert(mm_atcf_dial_safe("anonymous"));
	assert(mm_atcf_dial_safe(""));
	assert(!mm_atcf_dial_safe("a,foo=bar}"));
	assert(!mm_atcf_dial_safe("1000,sofia/gateway/x/1"));
	assert(!mm_atcf_dial_safe("1 2"));

	printf("test_atcf_util: all assertions passed\n");
	return 0;
}
