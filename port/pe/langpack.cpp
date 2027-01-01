#include "langpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef VP_LANGPACK_TEST
#include "vfs.h"
#include "vfs_disk.h"
#endif

namespace vp {
namespace pe {

bool langpack_head_good(const PackHead& h, uint64_t file_size) {
    if (h.magic != kPackMagic || h.version != kPackVersion || !h.count || h.count > kPackMost || !h.text_size || h.text_size > kPackTextMost) return false;
    return file_size == sizeof(PackHead) + uint64_t{h.count} * 8 + h.text_size;
}

int64_t langpack_index(const uint32_t* hashes, uint32_t count, uint32_t hash) {
    uint32_t low = 0, high = count;
    while (low < high) {
        const uint32_t mid = low + (high - low) / 2;
        if (hashes[mid] < hash) low = mid + 1;
        else high = mid;
    }
    return low < count && hashes[low] == hash ? int64_t{low} : int64_t{-1};  // not plain -1: with an unsigned low it becomes 0xFFFFFFFF
}

namespace {

constexpr int kMethods = 16, kGet = 2;

struct Pack {
    int disk = -1;               // file in the disk index, or -1 when it is in memory
    const char* memory = nullptr;
    uint32_t count = 0, text_size = 0;
    uint32_t* hashes = nullptr;
    uint32_t* offsets = nullptr;
    uint64_t texts_at = 0;
};

Pack g_pack;
void (*g_log)(const char*);
bool g_on, g_gave_up;
char g_status[160];
#ifdef VP_LANGPACK_TEST
const char* g_test_memory;
uint64_t g_test_size;
#endif

// Every text of the pack has an entry: one word, the methods the game calls. Which text it is comes from where the
// word is, so 580k entries cost 8 bytes each and no text is read before the game asks for it.
uint64_t g_methods[kMethods];
uint64_t* g_entries;
const char* g_blob;   // all texts, when there was memory for them
const char** g_read;  // else each text the first time it is asked for

void say(const char* line) {
    snprintf(g_status, sizeof g_status, "%s", line);
    if (g_log) g_log(line);
}

bool read(uint64_t at, void* out, size_t n) {
    if (g_pack.memory) return memcpy(out, g_pack.memory + at, n), true;
#ifdef VP_LANGPACK_TEST
    return false;
#else
    for (size_t done = 0; done < n;) {
        const int64_t got = disk_read(g_pack.disk, at + done, static_cast<char*>(out) + done, n - done);
        if (got <= 0) return false;
        done += static_cast<size_t>(got);
    }
    return true;
#endif
}

[[maybe_unused]] bool ends(const char* s, const char* end) {
    const size_t n = strlen(s), m = strlen(end);
    return n >= m && !strcmp(s + n - m, end);
}

// The first *.vilang the loader brought from the mods folder (on its disk, or small enough to be in memory).
bool find_file(uint64_t* size) {
#ifndef VP_LANGPACK_TEST
    for (int i = 0; i < disk_count(); i++)
        if (ends(disk_name(i), ".vilang")) return g_pack.disk = i, *size = disk_at(i)->size, true;
    for (int i = 0; i < kVfsFiles; i++) {
        const VfsFile& f = vfs_table()[i];
        if (!f.removed && f.data && ends(f.name, ".vilang")) return g_pack.memory = f.data, *size = f.size, true;
    }
#else
    if (g_test_memory) return g_pack.memory = g_test_memory, *size = g_test_size, true;
#endif
    return false;
}

const char* text_of(uint32_t index) {
    const uint32_t from = g_pack.offsets[index];
    if (g_blob) return g_blob + from;
    if (const char* done = __atomic_load_n(&g_read[index], __ATOMIC_ACQUIRE)) return done;
    const uint32_t to = index + 1 < g_pack.count ? g_pack.offsets[index + 1] : g_pack.text_size;
    if (from >= to || to > g_pack.text_size) return nullptr;
    char* const text = static_cast<char*>(malloc(size_t{to - from} + 1));
    if (!text || !read(g_pack.texts_at + from, text, to - from)) return free(text), nullptr;
    text[to - from] = 0;
    const char* none = nullptr;
    // Two threads may read the same text: the first one kept wins, the other copy goes.
    if (!__atomic_compare_exchange_n(&g_read[index], &none, text, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return free(text), none;
    return text;
}

bool no_text(const void*, int, void*) { return false; }
bool get_text(const uint64_t* self, int, uint8_t* record) {
    const char* const text = text_of(static_cast<uint32_t>(self - g_entries));
    if (!text) return false;
    memcpy(record + 0x18, &text, sizeof text);
    return true;
}

}

bool langpack_install(void (*log)(const char*)) {
    if (g_on || g_gave_up) return g_on;
    g_log = log;
    uint64_t size = 0;
    if (!find_file(&size)) return false;
    PackHead h{};
    char line[160];
    if (size < sizeof h || !read(0, &h, sizeof h) || !langpack_head_good(h, size)) {
        say("language pack: the .vilang file is not a pack of this version, the game keeps its own texts");
        return g_gave_up = true, false;
    }
    g_pack.count = h.count, g_pack.text_size = h.text_size, g_pack.texts_at = sizeof h + uint64_t{h.count} * 8;
    g_pack.hashes = static_cast<uint32_t*>(malloc(size_t{h.count} * 4));
    g_pack.offsets = static_cast<uint32_t*>(malloc(size_t{h.count} * 4));
    g_entries = static_cast<uint64_t*>(malloc(size_t{h.count} * 8));
    bool good = g_pack.hashes && g_pack.offsets && g_entries && read(sizeof h, g_pack.hashes, size_t{h.count} * 4) &&
                read(sizeof h + uint64_t{h.count} * 4, g_pack.offsets, size_t{h.count} * 4);
    for (uint32_t i = 1; good && i < h.count; i++) good = g_pack.hashes[i - 1] < g_pack.hashes[i] && g_pack.offsets[i - 1] <= g_pack.offsets[i];
    good = good && g_pack.offsets[h.count - 1] < h.text_size;
    if (good) {
        // All texts at once when there is room: nothing is read from disk while the game draws.
#ifdef VP_LANGPACK_TEST_LAZY
        char* const blob = nullptr;  // the test of reading each text when asked
        if (false) {}
#else
        char* const blob = g_pack.memory ? nullptr : static_cast<char*>(malloc(size_t{h.text_size} + 1));
        // In memory the texts are used where they are, so the last one must end in 0 like the file promises.
        if (g_pack.memory) g_blob = g_pack.memory[g_pack.texts_at + h.text_size - 1] ? nullptr : g_pack.memory + g_pack.texts_at, good = g_blob;
#endif
        else if (blob && read(g_pack.texts_at, blob, h.text_size)) blob[h.text_size] = 0, g_blob = blob;
        else free(blob), g_read = static_cast<const char**>(calloc(h.count, sizeof *g_read)), good = g_read;
    }
    if (!good) {
        free(g_pack.hashes), free(g_pack.offsets), free(g_entries), g_pack = Pack{}, g_entries = nullptr;
        say("language pack: could not read it whole, or its labels are not in order; the game keeps its own texts");
        return g_gave_up = true, false;
    }
    for (uint64_t& m : g_methods) m = reinterpret_cast<uint64_t>(&no_text);
    g_methods[kGet] = reinterpret_cast<uint64_t>(&get_text);
    for (uint32_t i = 0; i < h.count; i++) g_entries[i] = reinterpret_cast<uint64_t>(g_methods);
    snprintf(line, sizeof line, "language pack: %u texts (%u KB%s)", h.count, h.text_size >> 10, g_blob ? " in memory" : ", read when asked");
    say(line);
    __atomic_store_n(&g_on, true, __ATOMIC_RELEASE);
    return true;
}

bool langpack_on() { return __atomic_load_n(&g_on, __ATOMIC_ACQUIRE); }

const char* langpack_status() { return g_status; }
void langpack_say(const char* line) { say(line); }

void langpack_not_found() {
    if (g_on || g_gave_up) return;
    int files = 0;
#ifndef VP_LANGPACK_TEST
    files = disk_count();
    for (int i = 0; i < kVfsFiles; i++) files += vfs_table()[i].data && !vfs_table()[i].removed;
#endif
    char line[160];
    snprintf(line, sizeof line, "language pack: no .vilang file reached the game (%d mod files did)", files);
    say(line);
    g_gave_up = true;
}

const void* langpack_entry(uint32_t hash) {
    if (!hash || !langpack_on()) return nullptr;
    const int64_t index = langpack_index(g_pack.hashes, g_pack.count, hash);
    return index < 0 ? nullptr : &g_entries[index];
}

#ifdef VP_LANGPACK_TEST
void langpack_test_memory(const char* data, uint64_t size) { g_test_memory = data, g_test_size = size; }
#endif

}
}
