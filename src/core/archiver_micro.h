/*
 * Host archive I/O for BoltPack Micro.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_ARCHIVER_MICRO_H
#define BP_ARCHIVER_MICRO_H

#include "archiver.h"

typedef struct bp_micro_writer_s bp_micro_writer_t;

int bp_micro_create(bp_micro_writer_t **writer, bp_io_t *out, unsigned block_code,
                    bp_uint8 method, unsigned level);
int bp_micro_add(bp_micro_writer_t *writer, const char *name, bp_uint32 size, bp_io_t *source);
int bp_micro_finish(bp_micro_writer_t *writer);
void bp_micro_close(bp_micro_writer_t *writer);

#endif
