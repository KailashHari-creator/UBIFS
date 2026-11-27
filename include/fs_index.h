#ifndef UBIFS_FS_INDEX_H
#define UBIFS_FS_INDEX_H

#include "fs_core.h"
#include <stdio.h>

int fs_index_lookup(const FsContext *fs, uint64_t file_id, uint32_t page_index, FsDataEntry *result);

int fs_index_prepare(FsContext *pending, const FsContext *previous, uint64_t transaction);

int fs_index_accept_root(FsContext *fs, size_t record_slot);

int fs_index_dump(const FsContext *fs, FILE *output);

#endif