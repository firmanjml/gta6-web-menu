/* json.h — محلّل JSON صغير (DOM) + كاتب */
#ifndef MINIJSON_H
#define MINIJSON_H
#include <stdio.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JNode {
    JType t;
    char *key;            /* اسم الحقل لو داخل كائن */
    char *s;              /* نص (UTF-8) */
    double n;
    int b;
    struct JNode **kids;
    int nk, cap;
} JNode;

JNode *json_parse(const char *text, char *err, int errlen);
void   json_free(JNode *n);
JNode *json_get(const JNode *obj, const char *key);
const char *json_str(const JNode *obj, const char *key, const char *def);
double json_num(const JNode *obj, const char *key, double def);
void   json_write(FILE *f, const JNode *n, int indent);
void   json_write_str(FILE *f, const char *s);

#endif
