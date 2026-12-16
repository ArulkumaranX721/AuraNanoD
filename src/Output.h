#ifndef LURAXDB_OUTPUT_H
#define LURAXDB_OUTPUT_H

#include <stddef.h>

void output_capture_begin(void);
const char *output_capture_end(size_t *length);
void output_capture_discard(void);

#endif
