// T377: the web page of a core as it leaves the image (head, body in blocks, the length named) and the claim: one page at a time, the newest has it.
#include "check.h"
#include "webpage.h"
#include <stdlib.h>
#include <string.h>

int main()
{
    char h[2048];
    const int hn = webpage_head(h, sizeof(h));
    CHECK(hn > 0 && !strncmp(h, "HTTP/1.1 200 OK\r\n", 17) && !strcmp(h + hn - 4, "\r\n\r\n"));
    CHECK(strstr(h, "Content-Encoding: gzip\r\n") && strstr(h, "Cache-Control: no-store\r\n") && strstr(h, "Content-Security-Policy: default-src 'none'; script-src 'sha256-"));
    const char *l = strstr(h, "Content-Length: ");
    CHECK(l && atoi(l + 16) == webpage_size());
    char small[100];
    CHECK_EQ(webpage_head(small, sizeof(small)), -1);
    char b[1000];
    int at = 0, sum = 0, n;
    unsigned char first[2] = { 0, 0 };
    while ((n = webpage_read(&at, b, sizeof(b))) > 0) {
        if (!sum) memcpy(first, b, 2);
        sum += n;
    }
    CHECK(n == 0 && sum == webpage_size() && first[0] == 0x1f && first[1] == 0x8b);

    WebPageClaim a, c;
    webpage_claim(&a);
    CHECK_EQ(webpage_next(&a, b, sizeof(b)), 0);
    webpage_claim(&c);
    n = webpage_next(&a, b, sizeof(b));
    CHECK(n == 13 && !memcmp(b, "{\"t\":\"taken\"}", 13) && a.told);
    CHECK_EQ(webpage_next(&a, b, sizeof(b)), 0);
    CHECK_EQ(webpage_next(&c, b, sizeof(b)), 0);
    WebPageClaim t, u;                                              // T386 D12: a terminal beside the page; the second terminal takes over from the first
    webpage_claim(&t, true);
    CHECK_EQ(webpage_next(&c, b, sizeof(b)), 0);
    webpage_claim(&a);
    CHECK(webpage_next(&c, b, sizeof(b)) == 13 && webpage_next(&t, b, sizeof(b)) == 0);
    webpage_claim(&u, true);
    CHECK(webpage_next(&t, b, sizeof(b)) == 13 && webpage_next(&a, b, sizeof(b)) == 0 && webpage_next(&u, b, sizeof(b)) == 0);
    DONE("test_webpage");
}
