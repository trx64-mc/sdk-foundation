// T407: what the registry client and the host's core table (coretable.h) say to each other: a file of a listing, and what is kept of one .cor. Plain data, no code.
#ifndef HOST_RCCOR_H
#define HOST_RCCOR_H
#include <stdint.h>

#define RC_SOURCE_MAX 160          // the text of a .source record that is kept; a longer one is read from its file each time
#define RC_ETAG_MAX   96           // the server's mark of an index (ETag); a longer one is not sent back

struct RcFile {                    // one entry of a listing
    char name[56];
    bool dir;
    uint8_t state;                 // the client's own: 0 as listed, 1 to be read in a step, 2 a step has read it
    uint32_t size, mtime;          // as the listing gives them (FAT date << 16 | time)
};

struct RcCor {                     // what is kept of one .cor
    bool ok;                       // a core this host reads: version, name and bits are its manifest's
    bool need_source;              // the table holds the row and has not read its .source record yet
    bool have_source;              // source is the record's text ("": there is none)
    char version[24];
    char name[48];
    char bits[65];                 // the bitstream's SHA-256 ("" when the manifest names none)
    char sha[65];                  // the file's SHA-256 ("": not known)
    char source[RC_SOURCE_MAX];
};
#endif
