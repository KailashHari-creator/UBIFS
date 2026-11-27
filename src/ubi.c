#define _POSIX_C_SOURCE 200809L
#include "../include/ubi.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define UBI_MAGIC UINT32_C(0x55424931)
#define ECC_MAGIC UINT32_C(0x45434331)
#define META_CRC (FLASH_PAGE_SIZE - 4)
#define CACHE_SIZE 8
typedef struct Cache {
    int valid;
    dev_t device;
    ino_t inode;
    UbiInfo state;
    size_t meta_page;
} Cache;
static Cache caches[CACHE_SIZE];
static unsigned int replacement;
static UbiStats stats;
static uint32_t get32(const unsigned char *p)
{
    uint32_t value = 0;
    for (unsigned int i = 0; i < 4; i++)
        value |= (uint32_t)p[i] << (8 * i);
    return value;
}
static uint64_t get64(const unsigned char *p)
{
    uint64_t value = 0;
    for (unsigned int i = 0; i < 8; i++)
        value |= (uint64_t)p[i] << (8 * i);
    return value;
}
static void put32(unsigned char *p, uint32_t value)
{
    for (unsigned int i = 0; i < 4; i++)
        p[i] = (unsigned char)(value >> (8 * i));
}
static void put64(unsigned char *p, uint64_t value)
{
    for (unsigned int i = 0; i < 8; i++)
        p[i] = (unsigned char)(value >> (8 * i));
}
static uint32_t checksum(const unsigned char *p, size_t length)
{
    uint32_t value = UINT32_MAX;
    for (size_t i = 0; i < length; i++) {
        value ^= p[i];
        for (unsigned int bit = 0; bit < 8; bit++)
            value = (value >> 1) ^ ((value & 1) ? UINT32_C(0xEDB88320) : 0);
    }
    return value ^ UINT32_MAX;
}
static int transfer(int fd, unsigned char *p, size_t length, off_t offset, int writing)
{
    size_t done = 0;
    while (done < length) {
        ssize_t result = writing ?
            pwrite(fd, p + done, length - done, offset + (off_t)done) :
            pread(fd, p + done, length - done, offset + (off_t)done);
        if (result > 0)
            done += (size_t)result;
        else if (result == -1 && errno == EINTR)
            continue;
        else {
            if (result == 0)
                errno = EIO;
            return -1;
        }
    }
    return 0;
}
static int synchronize(int fd)
{
    int result;
    do {
        result = fsync(fd);
    } while (result == -1 && errno == EINTR);
    return result;
}
static unsigned int parity(unsigned int value)
{
    unsigned int result = 0;
    while (value != 0) {
        result ^= value & 1;
        value >>= 1;
    }
    return result;
}
static unsigned int ecc(const unsigned char *p)
{
    unsigned int syndrome = 0, overall = 0, position = 1;
    for (unsigned int bit = 0; bit < 4096; bit++) {
        while ((position & (position - 1)) == 0)
            position++;
        if ((p[bit / 8] >> (bit % 8)) & 1) {
            syndrome ^= position;
            overall ^= 1;
        }
        position++;
    }
    return syndrome | ((overall ^ parity(syndrome)) << 13);
}
static int correct(unsigned char *p, unsigned int stored)
{
    if (stored & 0xC000U)
        return -1;
    unsigned int calculated = ecc(p);
    unsigned int syndrome = (stored ^ calculated) & 0x1FFFU;
    unsigned int data_parity = ((calculated >> 13) & 1) ^ parity(calculated & 0x1FFFU);
    unsigned int overall = data_parity ^ parity(stored & 0x1FFFU) ^ ((stored >> 13) & 1);
    if (syndrome == 0 && overall == 0)
        return 0;
    if (overall == 0)
        return -1;
    if (syndrome == 0 || (syndrome & (syndrome - 1)) == 0)
        return 1;
    unsigned int position = 1;
    for (unsigned int bit = 0; bit < 4096; bit++) {
        while ((position & (position - 1)) == 0)
            position++;
        if (position == syndrome) {
            p[bit / 8] ^= (unsigned char)(1U << (bit % 8));
            return 1;
        }
        position++;
    }
    return -1;
}
static off_t page_offset(size_t physical_page)
{
    return (off_t)(physical_page * UBI_RAW_PAGE_SIZE);
}
static int physical_bad(int fd, size_t peb)
{
    unsigned char marker;
    off_t offset = page_offset(peb * FLASH_PAGES_PER_BLOCK) +
                   FLASH_PAGE_SIZE + UBI_OOB_SIZE - 1;
    if (transfer(fd, &marker, 1, offset, 0) == -1)
        return -1;
    return marker != 0xFF;
}
static int raw_read(int fd, size_t physical_page, unsigned char *data, int *programmed)
{
    unsigned char raw[UBI_RAW_PAGE_SIZE];
    if (transfer(fd, raw, sizeof(raw), page_offset(physical_page), 0) == -1)
        return -1;
    stats.page_reads++;
    size_t i = 0;
    while (i < sizeof(raw) && raw[i] == 0xFF)
        i++;
    *programmed = i != sizeof(raw);
    memcpy(data, raw, FLASH_PAGE_SIZE);
    if (!*programmed)
        return 0;
    if (get32(raw + FLASH_PAGE_SIZE) != ECC_MAGIC ||
        raw[FLASH_PAGE_SIZE + 4] != 0xA5) {
        errno = EBADMSG;
        stats.uncorrectable_reads++;
        return -1;
    }
    for (size_t chunk = 0; chunk < FLASH_PAGE_SIZE / 512; chunk++) {
        const unsigned char *p = raw + FLASH_PAGE_SIZE + 8 + 2 * chunk;
        int result = correct(data + chunk * 512, p[0] | (unsigned int)p[1] << 8);
        if (result == -1) {
            errno = EBADMSG;
            stats.uncorrectable_reads++;
            return -1;
        }
        stats.corrected_chunks += (unsigned int)result;
    }
    return 0;
}
static int raw_program(int fd, size_t physical_page, const unsigned char *data)
{
    int bad = physical_bad(fd, physical_page / FLASH_PAGES_PER_BLOCK);
    if (bad != 0) {
        if (bad > 0)
            errno = EIO;
        return -1;
    }
    unsigned char raw[UBI_RAW_PAGE_SIZE];
    if (transfer(fd, raw, sizeof(raw), page_offset(physical_page), 0) == -1)
        return -1;
    for (size_t i = 0; i < sizeof(raw); i++)
        if (raw[i] != 0xFF) {
            errno = EBUSY;
            return -1;
        }
    memset(raw, 0xFF, sizeof(raw));
    memcpy(raw, data, FLASH_PAGE_SIZE);
    put32(raw + FLASH_PAGE_SIZE, ECC_MAGIC);
    raw[FLASH_PAGE_SIZE + 4] = 0xA5;
    for (size_t chunk = 0; chunk < FLASH_PAGE_SIZE / 512; chunk++) {
        unsigned int value = ecc(data + chunk * 512);
        raw[FLASH_PAGE_SIZE + 8 + 2 * chunk] = (unsigned char)value;
        raw[FLASH_PAGE_SIZE + 9 + 2 * chunk] = (unsigned char)(value >> 8);
    }
    if (transfer(fd, raw, sizeof(raw), page_offset(physical_page), 1) == -1)
        return -1;
    stats.page_programs++;
    return 0;
}
static int raw_erase(int fd, size_t peb)
{
    int bad = physical_bad(fd, peb);
    if (bad != 0) {
        if (bad > 0)
            errno = EIO;
        return -1;
    }
    unsigned char raw[UBI_RAW_PAGE_SIZE];
    memset(raw, 0xFF, sizeof(raw));
    for (size_t i = 0; i < FLASH_PAGES_PER_BLOCK; i++)
        if (transfer(fd, raw, sizeof(raw),
                      page_offset(peb * FLASH_PAGES_PER_BLOCK + i), 1) == -1)
            return -1;
    stats.block_erases++;
    return 0;
}
static int mark_physical_bad(int fd, size_t peb)
{
    unsigned char zero = 0;
    off_t offset = page_offset(peb * FLASH_PAGES_PER_BLOCK) +
                   FLASH_PAGE_SIZE + UBI_OOB_SIZE - 1;
    return transfer(fd, &zero, 1, offset, 1);
}
static int decode_state(const unsigned char *p, UbiInfo *state)
{
    if (get32(p) != UBI_MAGIC || get32(p + 4) != 1 ||
        get32(p + 16) != FLASH_BLOCK_COUNT || get32(p + 20) != UBI_PEB_COUNT ||
        get32(p + 24) != FLASH_PAGES_PER_BLOCK ||
        get32(p + 28) != FLASH_PAGE_SIZE || get32(p + 32) != UBI_OOB_SIZE ||
        get32(p + META_CRC) != checksum(p, META_CRC))
        return -1;
    *state = (UbiInfo){0};
    state->generation = get64(p + 8);
    state->bad_mask = get32(p + 36);
    if (state->generation == 0 || (state->bad_mask & 3U) != 0 ||
        state->bad_mask >> UBI_PEB_COUNT)
        return -1;
    uint32_t used = 3;
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++) {
        uint32_t peb = get32(p + 40 + i * 4);
        if (peb < UBI_META_BLOCKS || peb >= UBI_PEB_COUNT ||
            (used & (UINT32_C(1) << peb)) ||
            (state->bad_mask & (UINT32_C(1) << peb)))
            return -1;
        state->mapping[i] = peb;
        used |= UINT32_C(1) << peb;
    }
    for (size_t i = 0; i < UBI_PEB_COUNT; i++)
        state->erase_count[i] = get64(p + 40 + FLASH_BLOCK_COUNT * 4 + i * 8);
    return 0;
}
static void encode_state(unsigned char *p, const UbiInfo *state)
{
    memset(p, 0xFF, FLASH_PAGE_SIZE);
    put32(p, UBI_MAGIC);
    put32(p + 4, 1);
    put64(p + 8, state->generation);
    put32(p + 16, FLASH_BLOCK_COUNT);
    put32(p + 20, UBI_PEB_COUNT);
    put32(p + 24, FLASH_PAGES_PER_BLOCK);
    put32(p + 28, FLASH_PAGE_SIZE);
    put32(p + 32, UBI_OOB_SIZE);
    put32(p + 36, state->bad_mask);
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++)
        put32(p + 40 + i * 4, state->mapping[i]);
    for (size_t i = 0; i < UBI_PEB_COUNT; i++)
        put64(p + 40 + FLASH_BLOCK_COUNT * 4 + i * 8, state->erase_count[i]);
    put32(p + META_CRC, checksum(p, META_CRC));
}
static Cache *attach(int fd, int force)
{
    struct stat info;
    if (fstat(fd, &info) == -1)
        return NULL;
    if (info.st_size != (off_t)UBI_RAW_IMAGE_SIZE) {
        errno = EINVAL;
        return NULL;
    }
    Cache *cache = NULL;
    for (size_t i = 0; i < CACHE_SIZE; i++)
        if (caches[i].valid && caches[i].device == info.st_dev &&
            caches[i].inode == info.st_ino) {
            cache = &caches[i];
            if (!force)
                return cache;
            break;
        }
    UbiInfo best = {0};
    size_t location = SIZE_MAX;
    unsigned char data[FLASH_PAGE_SIZE];
    for (size_t page = 0; page < UBI_META_BLOCKS * FLASH_PAGES_PER_BLOCK; page++) {
        int programmed;
        UbiInfo candidate;
        if (raw_read(fd, page, data, &programmed) == 0 && programmed &&
            decode_state(data, &candidate) == 0 &&
            candidate.generation > best.generation) {
            best = candidate;
            location = page;
        }
    }
    if (location == SIZE_MAX) {
        errno = EIO;
        return NULL;
    }
    for (size_t peb = UBI_META_BLOCKS; peb < UBI_PEB_COUNT; peb++) {
        int bad = physical_bad(fd, peb);
        if (bad == -1)
            return NULL;
        if (bad)
            best.bad_mask |= UINT32_C(1) << peb;
    }
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++)
        if (best.bad_mask & (UINT32_C(1) << best.mapping[i])) {
            errno = EIO;
            return NULL;
        }
    if (cache == NULL)
        cache = &caches[replacement++ % CACHE_SIZE];
    *cache = (Cache){.valid = 1, .device = info.st_dev, .inode = info.st_ino,
                     .state = best, .meta_page = location};
    return cache;
}
static int publish(int fd, Cache *cache, UbiInfo *pending)
{
    if (pending->generation == UINT64_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t bank = cache->meta_page == SIZE_MAX ? 0 :
                  cache->meta_page / FLASH_PAGES_PER_BLOCK;
    size_t page = cache->meta_page == SIZE_MAX ? 0 : cache->meta_page + 1;
    unsigned char raw[UBI_RAW_PAGE_SIZE];
    while (page < (bank + 1) * FLASH_PAGES_PER_BLOCK) {
        if (transfer(fd, raw, sizeof(raw), page_offset(page), 0) == -1)
            return -1;
        size_t i = 0;
        while (i < sizeof(raw) && raw[i] == 0xFF)
            i++;
        if (i == sizeof(raw))
            break;
        page++;
    }
    if (page == (bank + 1) * FLASH_PAGES_PER_BLOCK) {
        bank ^= 1;
        if (pending->erase_count[bank] == UINT64_MAX) {
            errno = EOVERFLOW;
            return -1;
        }
        if (raw_erase(fd, bank) == -1)
            return -1;
        pending->erase_count[bank]++;
        page = bank * FLASH_PAGES_PER_BLOCK;
    }
    pending->generation++;
    unsigned char data[FLASH_PAGE_SIZE];
    encode_state(data, pending);
    if (raw_program(fd, page, data) == -1 || synchronize(fd) == -1)
        return -1;
    cache->state = *pending;
    cache->meta_page = page;
    return 0;
}
static int spare(int fd, UbiInfo *state, int highest)
{
    uint32_t used = state->bad_mask | 3U;
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++)
        used |= UINT32_C(1) << state->mapping[i];
    int selected = -1;
    for (size_t peb = UBI_META_BLOCKS; peb < UBI_PEB_COUNT; peb++) {
        if (used & (UINT32_C(1) << peb))
            continue;
        int bad = physical_bad(fd, peb);
        if (bad == -1)
            return -1;
        if (bad || state->erase_count[peb] >= UBI_ERASE_LIMIT) {
            state->bad_mask |= UINT32_C(1) << peb;
            if (mark_physical_bad(fd, peb) == -1)
                return -1;
            continue;
        }
        if (selected == -1 ||
            (highest ? state->erase_count[peb] > state->erase_count[selected] :
                       state->erase_count[peb] < state->erase_count[selected]))
            selected = (int)peb;
    }
    if (selected == -1)
        errno = ENOSPC;
    return selected;
}
static int move_block(int fd, Cache *cache, size_t logical, int retiring,
                       int blank, size_t replace_page, const unsigned char *replacement_data,
                       int destination)
{
    UbiInfo pending = cache->state;
    uint32_t old = pending.mapping[logical];
    if (destination < 0)
        destination = spare(fd, &pending, 0);
    if (destination < 0)
        return -1;
    if (raw_erase(fd, (size_t)destination) == -1)
        return -1;
    pending.erase_count[destination]++;
    unsigned char data[FLASH_PAGE_SIZE];
    if (!blank) {
        for (size_t page = 0; page < FLASH_PAGES_PER_BLOCK; page++) {
            if (replacement_data != NULL && page == replace_page) {
                if (raw_program(fd, (size_t)destination * FLASH_PAGES_PER_BLOCK + page,
                                  replacement_data) == -1)
                    return -1;
                continue;
            }
            int programmed;
            if (raw_read(fd, old * FLASH_PAGES_PER_BLOCK + page,
                           data, &programmed) == -1) {
                if (errno != EBADMSG)
                    return -1;
                unsigned char damaged[UBI_RAW_PAGE_SIZE];
                if (transfer(fd, damaged, sizeof(damaged),
                              page_offset(old * FLASH_PAGES_PER_BLOCK + page), 0) == -1)
                    return -1;
                if (page == 0)
                    damaged[UBI_RAW_PAGE_SIZE - 1] = 0xFF;
                if (transfer(fd, damaged, sizeof(damaged),
                              page_offset((size_t)destination * FLASH_PAGES_PER_BLOCK + page),
                              1) == -1)
                    return -1;
                stats.page_programs++;
                continue;
            }
            if (programmed &&
                raw_program(fd, (size_t)destination * FLASH_PAGES_PER_BLOCK + page,
                              data) == -1)
                return -1;
        }
    }
    pending.mapping[logical] = (uint32_t)destination;
    if (retiring)
        pending.bad_mask |= UINT32_C(1) << old;
    if (synchronize(fd) == -1 || publish(fd, cache, &pending) == -1)
        return -1;
    if (retiring && mark_physical_bad(fd, old) == -1)
        return -1;
    return synchronize(fd);
}
static int static_level(int fd, Cache *cache)
{
    UbiInfo pending = cache->state;
    int free_peb = spare(fd, &pending, 1);
    if (free_peb < 0)
        return errno == ENOSPC ? 0 : -1;
    size_t cold = 0;
    for (size_t i = 1; i < FLASH_BLOCK_COUNT; i++)
        if (pending.erase_count[pending.mapping[i]] <
            pending.erase_count[pending.mapping[cold]])
            cold = i;
    uint64_t cold_count = pending.erase_count[pending.mapping[cold]];
    if (pending.erase_count[free_peb] <= cold_count ||
        pending.erase_count[free_peb] - cold_count < 4)
        return 0;
    return move_block(fd, cache, cold, 0, 0, 0, NULL, free_peb);
}
int ubi_detect(int fd)
{
    struct stat info;
    if (fstat(fd, &info) == -1)
        return -1;
    if (info.st_size == (off_t)FLASH_IMAGE_SIZE)
        return 0;
    return attach(fd, 0) != NULL ? 1 : -1;
}
int ubi_validate(int fd)
{
    struct stat info;
    if (fstat(fd, &info) == -1)
        return -1;
    if (info.st_size == (off_t)FLASH_IMAGE_SIZE)
        return 0;
    return attach(fd, 1) != NULL ? 0 : -1;
}
int ubi_format(int fd)
{
    struct stat original;
    if (fstat(fd, &original) == -1)
        return -1;
    if (original.st_size != 0) {
        errno = EEXIST;
        return -1;
    }
    if (ftruncate(fd, UBI_RAW_IMAGE_SIZE) == -1)
        return -1;
    unsigned char raw[UBI_RAW_PAGE_SIZE];
    memset(raw, 0xFF, sizeof(raw));
    for (size_t page = 0; page < UBI_PEB_COUNT * FLASH_PAGES_PER_BLOCK; page++)
        if (transfer(fd, raw, sizeof(raw), page_offset(page), 1) == -1)
            return -1;
    struct stat info;
    if (fstat(fd, &info) == -1)
        return -1;
    Cache *cache = NULL;
    for (size_t i = 0; i < CACHE_SIZE; i++)
        if (caches[i].valid && caches[i].device == info.st_dev &&
            caches[i].inode == info.st_ino)
            cache = &caches[i];
    if (cache == NULL)
        cache = &caches[replacement++ % CACHE_SIZE];
    *cache = (Cache){.valid = 1, .device = info.st_dev, .inode = info.st_ino,
                     .meta_page = SIZE_MAX};
    UbiInfo state = {0};
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++)
        state.mapping[i] = UBI_META_BLOCKS + (uint32_t)i;
    for (size_t i = 0; i < UBI_PEB_COUNT; i++)
        state.erase_count[i] = 1;
    return publish(fd, cache, &state);
}
int ubi_read_page(int fd, size_t page, unsigned char *buffer)
{
    if (page >= FLASH_PAGE_COUNT || buffer == NULL) {
        errno = EINVAL;
        return -1;
    }
    Cache *cache = attach(fd, 0);
    if (cache == NULL)
        return -1;
    size_t physical = cache->state.mapping[page / FLASH_PAGES_PER_BLOCK] *
                      FLASH_PAGES_PER_BLOCK + page % FLASH_PAGES_PER_BLOCK;
    int programmed;
    return raw_read(fd, physical, buffer, &programmed);
}
int ubi_program_page(int fd, size_t page, const unsigned char *buffer)
{
    if (page >= FLASH_PAGE_COUNT || buffer == NULL) {
        errno = EINVAL;
        return -1;
    }
    Cache *cache = attach(fd, 0);
    if (cache == NULL)
        return -1;
    size_t logical = page / FLASH_PAGES_PER_BLOCK;
    size_t within = page % FLASH_PAGES_PER_BLOCK;
    size_t physical = cache->state.mapping[logical] * FLASH_PAGES_PER_BLOCK + within;
    if (raw_program(fd, physical, buffer) == 0)
        return 0;
    if (errno == EBUSY || errno == EBADF || errno == EACCES)
        return -1;
    return move_block(fd, cache, logical, 1, 0, within, buffer, -1);
}
int ubi_erase_block(int fd, size_t block)
{
    if (block >= FLASH_BLOCK_COUNT) {
        errno = EINVAL;
        return -1;
    }
    Cache *cache = attach(fd, 0);
    if (cache == NULL)
        return -1;
    if (move_block(fd, cache, block, 0, 1, 0, NULL, -1) == -1)
        return -1;
    return static_level(fd, cache);
}
int ubi_mark_bad(int fd, size_t peb)
{
    if (peb < UBI_META_BLOCKS || peb >= UBI_PEB_COUNT) {
        errno = EINVAL;
        return -1;
    }
    Cache *cache = attach(fd, 0);
    if (cache == NULL)
        return -1;
    if (cache->state.bad_mask & (UINT32_C(1) << peb))
        return 0;
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++)
        if (cache->state.mapping[i] == peb)
            return move_block(fd, cache, i, 1, 0, 0, NULL, -1);
    UbiInfo pending = cache->state;
    pending.bad_mask |= UINT32_C(1) << peb;
    if (publish(fd, cache, &pending) == -1 || mark_physical_bad(fd, peb) == -1)
        return -1;
    return synchronize(fd);
}
int ubi_scrub(int fd, size_t block)
{
    if (block >= FLASH_BLOCK_COUNT) {
        errno = EINVAL;
        return -1;
    }
    Cache *cache = attach(fd, 0);
    return cache == NULL ? -1 : move_block(fd, cache, block, 0, 0, 0, NULL, -1);
}
int ubi_flip_bit(int fd, size_t peb, size_t page, size_t byte, unsigned int bit)
{
    if (peb < UBI_META_BLOCKS || peb >= UBI_PEB_COUNT ||
        page >= FLASH_PAGES_PER_BLOCK || byte >= FLASH_PAGE_SIZE || bit >= 8) {
        errno = EINVAL;
        return -1;
    }
    unsigned char value;
    off_t offset = page_offset(peb * FLASH_PAGES_PER_BLOCK + page) + (off_t)byte;
    if (transfer(fd, &value, 1, offset, 0) == -1)
        return -1;
    value ^= (unsigned char)(1U << bit);
    if (transfer(fd, &value, 1, offset, 1) == -1)
        return -1;
    return synchronize(fd);
}
int ubi_get_info(int fd, UbiInfo *info)
{
    if (info == NULL) {
        errno = EINVAL;
        return -1;
    }
    Cache *cache = attach(fd, 1);
    if (cache == NULL)
        return -1;
    *info = cache->state;
    return 0;
}
void ubi_get_stats(UbiStats *result)
{
    if (result != NULL)
        *result = stats;
}
