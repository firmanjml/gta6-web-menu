/* json.h: a small JSON parser (DOM). */
#ifndef MINIJSON_H
#define MINIJSON_H

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JNode {
    JType t;
    char *key;              /* the field name, when inside an object */
    char *s;                /* string value (UTF-8) */
    double n;
    int b;
    struct JNode **kids;
    int nk, cap;
} JNode;

/* On an error returns NULL and writes "JSON line N: ..." into err. */
JNode *json_parse(const char *text, char *err, int errlen);
void   json_free(JNode *n);
/* Lookups in an object; they return NULL / def when obj is not an object or has no such field of that type. */
JNode *json_get(const JNode *obj, const char *key);
const char *json_str(const JNode *obj, const char *key, const char *def);
double json_num(const JNode *obj, const char *key, double def);

#endif
