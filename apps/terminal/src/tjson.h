// A reader for the board's answers: the text is cut up in place, the values are nodes in memory the caller gives. Numbers are whole numbers (a fraction is cut off).
#ifndef TERMINAL_TJSON_H
#define TERMINAL_TJSON_H

#include <stdint.h>

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

struct J {
    uint8_t type;
    const char *key;                     // "" outside an object
    const char *str;                     // J_STR; "" else
    int64_t num;                         // J_NUM, J_BOOL
    J *child, *next;
};

int json_count(const char *text);                           // nodes `text` can need
J *json_parse(char *text, J *nodes, int max);               // null: not JSON, or more nodes than max

// All of them take a null `v` and answer the empty value.
const J *json_get(const J *v, const char *key);             // a member of an object
const char *json_str(const J *v, const char *key);          // "" when it is no string
int64_t json_num(const J *v, const char *key);              // 0 when it is no number
bool json_true(const J *v, const char *key);
const J *json_first(const J *v, const char *key);           // the first value of the array member

#endif
