// The web page of a running core (T377): one gzip document in the image, sent as it is, and the claim that keeps it to one page at a time (T360 D14). Pure: tests/coreapp/test_webpage.cc.
#ifndef COREAPP_WEBPAGE_H
#define COREAPP_WEBPAGE_H

#include <stdint.h>

int webpage_head(char *out, int cap);                  // the status line and the headers; -1 when they do not fit
int webpage_read(int *at, char *out, int cap);         // the next block of the body, 0 at its end
int webpage_size();

struct WebPageClaim {
    uint32_t epoch;
    bool terminal, told;
};
void webpage_claim(WebPageClaim *p, bool terminal = false);   // a new session has the page; a terminal has a place of its own beside it (T386 D12)
int webpage_next(WebPageClaim *p, char *out, int cap); // the message for a session that lost it (once), else 0

#endif
