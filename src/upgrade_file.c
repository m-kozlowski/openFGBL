#include <fgbl/crc.h>
#include "upgrade_file.h"
#include "bytes.h"
#include "openfgbl/boot_contract.h"

/* nor:2, uC/FS NOR low format 4.1. Slot numbers in the map are one-based. */
enum {
    BASE = 0xa80000, BLOCKS = 88, BLOCK = 65536, BLOCK_HEADER = 32,
    SECTOR = 2048, RECORD_HEADER = 16, RECORD = SECTOR + RECORD_HEADER,
    SLOTS = (BLOCK - BLOCK_HEADER) / RECORD,
    PHYSICAL = BLOCKS * SLOTS, LOGICAL = PHYSICAL - PHYSICAL / 10,
    FAT_BYTES = ((LOGICAL + 2) * 3 + 1) / 2,
    BAD_SLOT = UINT16_MAX,
};

static uint16_t mapping[LOGICAL];
static uint16_t file_sectors[LOGICAL];
static uint8_t record[RECORD];
static uint16_t cached_slot;

static bool valid_record(const uint8_t *data, uint16_t length)
{
    if (length == RECORD_HEADER) {
        /* Retired, reserved and erased slots have no current header CRC. */
        uint32_t status = get_u32(data + 4);
        if (status == 0 || status == 0xffffff00u || status == UINT32_MAX) return true;
    }
    unsigned header = length == BLOCK_HEADER ? BLOCK_HEADER : RECORD_HEADER;
    if (get_u16(data + header - 2) != fgbl_crc16(data, header - 2)) return false;
    return length != RECORD || get_u16(data + 8) == fgbl_crc16(data + RECORD_HEADER, SECTOR);
}

/* One retry per physical read. A full record shares the retry between
 * the header and data CRCs. Transport errors stop the operation. */
static FgblStorageResult read_nor(UpgradeFile *file, uint32_t offset, uint8_t *data, uint16_t length)
{
    for (unsigned attempt = 0; attempt < 2; attempt++) {
        if (attempt && *file->retries != UINT16_MAX) ++*file->retries;
        if (fgbl_read(file->store, FGBL_TARGET_SPIN, BASE + offset, data, length) != STORAGE_OK) {
            file->read_error = true;
            return STORAGE_READ_FAILURE;
        }
        if (!valid_record(data, length)) continue;
        if (attempt && *file->recovered != UINT16_MAX) ++*file->recovered;
        return STORAGE_OK;
    }
    return STORAGE_VERIFY_FAILURE;
}

static uint32_t slot_offset(unsigned index)
{
    return index / SLOTS * BLOCK + BLOCK_HEADER + index % SLOTS * RECORD;
}

static bool map_volume(UpgradeFile *file)
{
    uint8_t header[BLOCK_HEADER];
    unsigned missing = 0;
    cached_slot = 0;
    for (unsigned i = 0; i < LOGICAL; i++) mapping[i] = 0;
    for (unsigned block = 0; block < BLOCKS; block++) {
        FgblStorageResult result = read_nor(file, block * BLOCK, header, BLOCK_HEADER);
        if (result == STORAGE_READ_FAILURE) return false;
        if (result != STORAGE_OK || !bytes_equal(header, "FS NOR  ", 8) ||
            get_u16(header + 12) != 0x0401 || get_u16(header + 14) != SECTOR ||
            get_u16(header + 16) != BLOCKS) {
            if (++missing > 1) return false; /* One block can be undergoing compaction. */
            continue;
        }
        for (unsigned i = block * SLOTS; i < (block + 1) * SLOTS; i++) {
            result = read_nor(file, slot_offset(i), header, RECORD_HEADER);
            if (result == STORAGE_READ_FAILURE) return false;
            uint32_t sector = get_u32(header);
            /* A damaged first active slot must not turn into a zero-filled
             * hole or let a later duplicate win. Fail if the file uses it. */
            if (get_u32(header + 4) == 0xffff0000u && sector < LOGICAL && !mapping[sector])
                mapping[sector] = result == STORAGE_OK ? i + 1 : BAD_SLOT;
        }
    }
    return true;
}

static const uint8_t *read_sector(UpgradeFile *file, unsigned sector)
{
    if (sector >= LOGICAL) return NULL;
    unsigned slot = mapping[sector];
    if (slot == BAD_SLOT) {
        file->read_error = true;
        return NULL;
    }
    if (!slot) {
        /* APPL drops the mapping when it writes a sector of zeros. */
        cached_slot = 0;
        for (unsigned i = RECORD_HEADER; i < RECORD; i++) record[i] = 0;
    } else if (slot != cached_slot) {
        cached_slot = 0;
        if (read_nor(file, slot_offset(slot - 1), record, RECORD) != STORAGE_OK ||
            get_u32(record) != sector || get_u32(record + 4) != 0xffff0000u) {
            file->read_error = true;
            return NULL;
        }
        cached_slot = slot;
    }
    return record + RECORD_HEADER;
}

/* FAT12. Only the root, UPGRADE directory and staging file are traversed. */
static uint8_t fat[FAT_BYTES];
static uint8_t visited[(LOGICAL + 2 + 7) / 8];
static unsigned fat_start, fat_bytes, root, root_entries;
static unsigned data_start, sectors_per_cluster, cluster_limit;

static bool start_cluster(unsigned cluster, unsigned *first, unsigned *next)
{
    if (cluster < 2 || cluster >= cluster_limit) return false;
    unsigned bit = 1u << (cluster % 8);
    if (visited[cluster / 8] & bit) return false;
    visited[cluster / 8] |= bit;
    *first = data_start + (cluster - 2) * sectors_per_cluster;
    unsigned pair = get_u16(fat + cluster * 3 / 2);
    *next = (cluster & 1u) ? pair >> 4 : pair & 0xfffu;
    return true;
}

/* True with no match means the caller can continue in the next cluster. */
static bool find_entry(UpgradeFile *file, unsigned first, unsigned entries,
                       const char *name, bool directory, const uint8_t **found)
{
    *found = NULL;
    for (unsigned pos = 0; pos < entries; pos += SECTOR / 32) {
        const uint8_t *sector = read_sector(file, first++);
        if (!sector) return false;
        for (unsigned i = 0; i < SECTOR / 32 && pos + i < entries; i++) {
            const uint8_t *entry = sector + 32 * i;
            if (!entry[0]) {
                file->missing = true;
                return false;
            }
            if (entry[0] == 0xe5 || (entry[11] & 0x08) || ((entry[11] & 0x10) != 0) != directory)
                continue;
            if (bytes_equal(entry, name, 11)) {
                *found = entry;
                return true;
            }
        }
    }
    return true;
}

/* The storage probe ends with the FAT boot sector. Further reads belong
 * to file open and validation, with different retry semantics. */
bool upgrade_mount(UpgradeFile *file, const FgblStorage *store, uint16_t *retries, uint16_t *recovered)
{
    *file = (UpgradeFile){.store = store, .retries = retries, .recovered = recovered};
    if (!map_volume(file)) return false;
    const uint8_t *boot = read_sector(file, 0);
    if (!boot || get_u16(boot + 510) != 0xaa55 || get_u16(boot + 11) != SECTOR) return false;
    sectors_per_cluster = boot[13];
    fat_start = get_u16(boot + 14);
    unsigned copies = boot[16];
    root_entries = get_u16(boot + 17);
    unsigned total = get_u16(boot + 19), fat_size = get_u16(boot + 22);
    if (!total) total = get_u32(boot + 32);
    root = fat_start + copies * fat_size;
    data_start = root + (root_entries * 32 + SECTOR - 1) / SECTOR;
    if (!sectors_per_cluster || sectors_per_cluster > 65536 / SECTOR ||
        (sectors_per_cluster & (sectors_per_cluster - 1)) || !fat_start || !copies || copies > 2 ||
        !root_entries || total > LOGICAL || data_start >= total) return false;
    cluster_limit = 2 + (total - data_start) / sectors_per_cluster;
    fat_bytes = (cluster_limit * 3 + 1) / 2;
    return fat_bytes <= fat_size * SECTOR;
}

bool upgrade_open(UpgradeFile *file)
{
    for (unsigned pos = 0; pos < fat_bytes; pos += SECTOR) {
        const uint8_t *part = read_sector(file, fat_start + pos / SECTOR);
        if (!part) return false;
        for (unsigned i = 0; i < SECTOR && pos + i < fat_bytes; i++) fat[pos + i] = part[i];
    }
    for (unsigned i = 0; i < sizeof(visited); i++) visited[i] = 0;

    const uint8_t *entry;
    if (!find_entry(file, root, root_entries, "UPGRADE    ", true, &entry)) return false;
    if (!entry) {
        file->missing = true;
        return false;
    }
    unsigned cluster = get_u16(entry + 26), first;
    do {
        if (!start_cluster(cluster, &first, &cluster)) return false;
        if (!find_entry(file, first, sectors_per_cluster * (SECTOR / 32), "UPGRADE ABC", false, &entry))
            return false;
        if (!entry && cluster >= 0xff8) {
            file->missing = true;
            return false;
        }
    } while (!entry);

    unsigned allocation = get_u32(entry + 28);
    if (allocation < 4 || allocation > (cluster_limit - 2) * sectors_per_cluster * SECTOR) return false;
    cluster = get_u16(entry + 26);
    unsigned count = (allocation + SECTOR - 1) / SECTOR;
    for (unsigned pos = 0; pos < count; pos += sectors_per_cluster) {
        if (!start_cluster(cluster, &first, &cluster)) return false;
        for (unsigned i = 0; i < sectors_per_cluster && pos + i < count; i++)
            file_sectors[pos + i] = first + i;
    }
    if (cluster < 0xff8) return false;
    const uint8_t *prefix = read_sector(file, file_sectors[0]);
    if (!prefix) return false;
    file->size = get_u32(prefix);
    return file->size && file->size <= allocation - 4;
}

bool upgrade_read(UpgradeFile *file, uint32_t offset, uint8_t *out, uint32_t size)
{
    if (offset > file->size || size > file->size - offset) return false;
    offset += 4;
    while (size) {
        const uint8_t *sector = read_sector(file, file_sectors[offset / SECTOR]);
        if (!sector) return false;
        unsigned start = offset % SECTOR;
        unsigned n = SECTOR - start;
        if (n > size) n = size;
        for (unsigned i = 0; i < n; i++) *out++ = sector[start + i];
        offset += n;
        size -= n;
    }
    return true;
}
