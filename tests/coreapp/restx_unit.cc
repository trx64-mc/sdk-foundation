// The table "restx" of the units that link restx.cc (the Ultimate's routes): without restinput_http.cc, the unit sets rest_input itself (test_rest.cc) or leaves the route at 501.
const void *restx_core(void);

const void *restx_table(void)
{
    return restx_core();
}
