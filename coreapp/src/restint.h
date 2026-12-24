// What rest.cc (the base's routes) hands to the block ultimate_rest (restx.cc, T354 D16): the answers, the arguments of a request, the hooks and the temp files the board gave. Kernel-internal, not an
// interface of the SDK; the block reaches the kernel through these functions and the kernel the block only through its table (restxapi.h).
#ifndef COREAPP_RESTINT_H
#define COREAPP_RESTINT_H

#include "rest.h"

#define BODY_AT 192                                   // a body built in place starts here: the header is written in front of it once its length is known

int rest_respond(char *out, int cap, int status, const char *body, int blen);
int rest_respond_inplace(char *out, int cap, int status, int blen);
int rest_respond_text(char *out, int cap, int status, const char *msg);
// Fills `o` from "a=1&b=x" (percent decoded); the arguments of a request: its query, then its body (a JSON object or a form).
bool rest_form_into(const char *s, JsonObj *o, char *why, int whylen);
bool rest_args_of(const HttpReq &q, JsonObj *o, char *why, int whylen);
const RestHooks &rest_hooks();
const RestTemp &rest_temp();

#endif
