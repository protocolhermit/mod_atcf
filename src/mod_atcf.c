#include <switch.h>

SWITCH_MODULE_LOAD_FUNCTION(mod_atcf_load);
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_atcf_shutdown);
SWITCH_MODULE_DEFINITION(mod_atcf, mod_atcf_load, mod_atcf_shutdown, NULL);

SWITCH_STANDARD_APP(atcf_inbound_function)
{
	/* wired up in Task 4/5 */
	(void)session; (void)data;
}

SWITCH_STANDARD_API(atcf_api_function)
{
	if (zstr(cmd) || !strcasecmp(cmd, "status")) {
		stream->write_function(stream, "mod_atcf: up\n");
	} else {
		stream->write_function(stream, "-ERR usage: atcf status|anchors|reload\n");
	}
	return SWITCH_STATUS_SUCCESS;
}

SWITCH_MODULE_LOAD_FUNCTION(mod_atcf_load)
{
	switch_application_interface_t *app_interface;
	switch_api_interface_t *api_interface;

	*module_interface = switch_loadable_module_create_module_interface(pool, modname);

	SWITCH_ADD_APP(app_interface, "atcf_inbound", "ATCF inbound access-leg pipeline",
	               "Anchor the access leg and recognize SRVCC handover requests",
	               atcf_inbound_function, "", SAF_NONE);
	SWITCH_ADD_API(api_interface, "atcf", "ATCF/ATGW API", atcf_api_function,
	               "status|anchors|reload");

	switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE, "atcf: module loaded\n");
	return SWITCH_STATUS_SUCCESS;
}

SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_atcf_shutdown)
{
	return SWITCH_STATUS_SUCCESS;
}
