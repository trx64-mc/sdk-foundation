// The table of the block ultimate_rest (T354 D16): the base asks it for the Ultimate's REST routes (restxapi.h). The block's route machine:input is restinput_http.cc's on the board: bound here, once.
#include "restx.h"
#include "restinput.h"

const void *restx_core(void);

const void *restx_table(void)
{
    if (!rest_input) {
        restx_bind(&rest_input);
    }
    return restx_core();
}
