// cloud · read-only File Provider state of one file. See cloud.c.
#ifndef X_T4_CLOUD_H
#define X_T4_CLOUD_H
#include <string.h>
// Prints the keys. Returns 0 if macOS calls the file ubiquitous (a cloud item), 1 if not, -1 on error.
// *uploaded: 1 yes, 0 no, -1 no value, -2 error.
int cloud_state(const char *path, int *uploaded);
#endif
