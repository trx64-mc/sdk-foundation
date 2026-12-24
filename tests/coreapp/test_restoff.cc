// T354 D16, issue #505: a core whose record has no_ultimate_rest is built without the block ultimate_rest (restx.cc, restinput_http.cc): this unit links rest.cc and not the block, as that
// application is linked. Each route of the Ultimate answers 404 "No such route", whatever its method and body, a batch above REST_INPUT_BODY_MAX included (no 400 of its own); everything else is
// as it was (test_rest.cc: /v1/info, ops, state, events, the operations, the WebSocket handshake), and /v1/info says that the routes are off. The same list of routes is 200/501/405/... in test_rest.cc.
#include "test_rest_rig.h"

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    {
        CHECK(restx_api() == 0);                                       // nothing exports the table: the application has not the block
        Rig r;
        struct Route { const char *method, *path; const char *body; };
        static const Route routes[] = {
            { "GET", "/v1/version", 0 },
            { "GET", "/v1/drives", 0 },
            { "GET", "/v1/machine:input", 0 },
            { "POST", "/v1/machine:input", "{\"events\":[{\"kind\":\"release_all\"}]}" },
            { "PUT", "/v1/apps:run_file?app=trxmon", 0 },
            { "PUT", "/v1/apps/trxmon:run", 0 },
            { "PUT", "/v1/machine:reset", 0 },
            { "PUT", "/v1/machine:reboot", 0 },
            { "PUT", "/v1/machine:poweroff", 0 },
            { "PUT", "/v1/machine:reload_roms", 0 },
            { "GET", "/v1/machine:readmem?address=0&length=2", 0 },
            { "PUT", "/v1/machine:writemem?address=0&data=00", 0 },
            { "PUT", "/v1/runners:run_prg?file=%2Fx.prg", 0 },
            { "POST", "/v1/runners:run_prg", "PRG" },
            { "PUT", "/v1/runners:load_prg?file=%2Fx.prg", 0 },
            { "PUT", "/v1/runners:run_crt?file=%2Fx.crt", 0 },
            { "PUT", "/v1/drives/a:mount?image=%2Fx.d64", 0 },
            { "POST", "/v1/drives/a:mount?type=d64", "D64" },
            { "PUT", "/v1/drives/a:remove", 0 },
            { "PUT", "/v1/drives/b:reset", 0 },
            { "PUT", "/v1/streams/video:start?ip=host", 0 },
            { "PUT", "/v1/streams/debug:stop", 0 },
            { "GET", "/v1/configs/Video/Smoothing", 0 },
            { "PUT", "/v1/configs/Video/Smoothing?value=1", 0 },
            { "PUT", "/v1/configs:reset_to_default", 0 },
        };
        for (const Route &rt : routes) {
            Resp x = http(r, rt.method, rt.path, rt.body ? rt.body : "", rt.body ? "application/json" : "");
            CHECK_EQ(x.status, 404);
            if (x.status != 404) printf("  %s %s\n", rt.method, rt.path);
            CHECK(has(x.body, "No such route"));
        }
        Resp big = http(r, "POST", "/v1/machine:input", std::string(REST_INPUT_BODY_MAX + 1, ' '), "application/json");
        CHECK_EQ(big.status, 413);                                     // the reader's own cap for a body nobody planned (as any unknown POST), not the route's 400
        CHECK(!has(big.body, "JSON body is too large"));
        Resp small = http(r, "POST", "/v1/machine:input", std::string(100, ' '), "application/json");
        CHECK_EQ(small.status, 404);
        CHECK_EQ(http(r, "PUT", "/v1/machine:input").status, 404);     // a method the route has not is as unknown as the route
    }
    {   // what stays: info (with the word that the routes are off), ops, state, events, the operation behind a route, the WebSocket
        Rig r;
        Resp i = http(r, "GET", "/v1/info");
        CHECK_EQ(i.status, 200);
        CHECK(has(i.body, "\"core\":\"Test Machine\"") && has(i.body, "\"api\":1") && has(i.body, ",\"ultimate_rest\":false,\"errors\":[]}"));
        CHECK_EQ(http(r, "GET", "/v1/ops").status, 200);
        CHECK_EQ(http(r, "GET", "/v1/ops/zz.fresh").status, 200);
        CHECK_EQ(http(r, "GET", "/v1/state").status, 200);
        CHECK_EQ(http(r, "GET", "/v1/state/zz.text").status, 200);
        CHECK_EQ(http(r, "GET", "/v1/events").status, 200);
        Resp op = http(r, "POST", "/v1/ops/zz.fresh?mode=2&level=4&path=%2Fx&on=false");
        CHECK_EQ(op.status, 200); CHECK_EQ(g_fresh_calls, 1);          // the operations a route calls are still there, by their name
        CHECK_EQ(http(r, "POST", "/v1/ops/prg.run", "path=%2Fx.prg", "application/x-www-form-urlencoded").status, 200);
        CHECK_STR(g_run_path.c_str(), "/x.prg");
        CHECK_EQ(http(r, "GET", "/v1/report").status, 501);            // no report function in a bench, as in test_rest.cc
        CHECK_EQ(http(r, "PUT", "/v1/ops").status, 405);               // a base route with another method: 405, as before
        CHECK_EQ(http(r, "GET", "/v1/nothing").status, 404);
        CHECK_EQ(http(r, "GET", "/index.html").status, 404);
        Resp up = http(r, "GET", "/v1/ws", "", "", "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n");
        CHECK_EQ(up.status, 101); CHECK(up.ws);
    }
    DONE("test_restoff");
}
