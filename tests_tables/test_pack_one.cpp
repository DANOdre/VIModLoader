// PC check of the whole pack path with a pack of one text (issue #36, Mohammed70001): only that label changes, every
// other text keeps the game's own entry, in listed and streamed tables alike.
// Build: g++ -std=c++17 -I port tests_tables/test_pack_one.cpp port/pe/langpack.cpp port/pe/label_tables.cpp -o /tmp/tp && /tmp/tp
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "../port/pe/label_tables.h"
#include "../port/pe/labels.h"
#include "../port/pe/langpack.h"
#include "../port/rt/host_api.h"

namespace vp {
bool host_readable(uint64_t, uint64_t) { return true; }
bool host_writable(uint64_t, uint64_t) { return true; }
HostRegion host_region_now(uint64_t at) { return {at & ~0xFFFull, (at & ~0xFFFull) + (1ull << 40), true, true, true}; }
namespace pe {
uint64_t real_us() { return 0; }
bool label_entry(uint64_t) { return false; }
void labels_also(const void* (*)(uint32_t)) {}
Labels labels_hook() { return Labels::Never; }  // FW 13/14: the game's code can't be changed, tables only
static std::vector<uint8_t> g_file;
int pack_files(PackFile* out, int) {
    memset(out, 0, sizeof *out);
    strcpy(out->name, "uno.vilang"), out->size = g_file.size(), out->memory = g_file.data();
    return 1;
}
int pack_ask(int, uint64_t, uint32_t) { return -1; }
int pack_look(int, const void**) { return -1; }
void pack_drop(int) {}
}
}
static void lock(uint64_t) {}

struct Seat { uint32_t hash, unused; uint64_t entry; };
struct Group { uint8_t mark[16]; Seat seat[16]; };
struct MapHead { uint32_t groups, pad; Group* first; };
static MapHead* make_map(const std::vector<uint32_t>& hashes, uint32_t ngroups) {
    Group* g = static_cast<Group*>(calloc(ngroups, sizeof(Group)));
    for (uint32_t i = 0; i < ngroups; i++) memset(g[i].mark, 0x80, 16);
    for (uint32_t h : hashes)
        for (uint32_t k = h >> 7 & (ngroups - 1);; k = (k + 1) & (ngroups - 1)) {
            int s = -1;
            for (int j = 0; j < 16; j++) if (g[k].mark[j] == 0x80) { s = j; break; }
            if (s < 0) continue;
            g[k].mark[s] = h & 0x7F, g[k].seat[s] = {h, 0, 0x1111};
            break;
        }
    MapHead* m = static_cast<MapHead*>(calloc(1, sizeof(MapHead)));
    m->groups = ngroups, m->first = g;
    return m;
}
static uint32_t changed(MapHead* m, uint32_t* which) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < m->groups; k++)
        for (int j = 0; j < 16; j++)
            if (m->first[k].mark[j] < 0x80 && m->first[k].seat[j].entry != 0x1111) n++, *which = m->first[k].seat[j].hash;
    return n;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::vector<uint32_t> ui, talk;
    for (uint32_t i = 1; i <= 3000; i++) ui.push_back(i * 2654435761u | 1);
    for (uint32_t i = 1; i <= 300; i++) talk.push_back(i * 40503u * 7919u | 2);
    const uint32_t wanted = talk[123];

    // the pack: one label, "MO_SUBTITLE_EXAMPLE"-sized text
    const char text[] = "Ahoj, tohle je test";
    vp::pe::PackHead h{vp::pe::kPackMagic, vp::pe::kPackVersion, 1, sizeof text};
    auto& f = vp::pe::g_file;
    f.resize(sizeof h + 8 + sizeof text);
    memcpy(f.data(), &h, sizeof h);
    const uint32_t off = 0;
    memcpy(f.data() + 16, &wanted, 4), memcpy(f.data() + 20, &off, 4), memcpy(f.data() + 24, text, sizeof text);
    assert(f.size() == 44);  // the tester's files were 44 bytes

    uint8_t* store = static_cast<uint8_t*>(calloc(1, 0x200));
    const uint32_t count = 64;
    uint64_t* slots = static_cast<uint64_t*>(calloc(count, 8));
    uint8_t* there = static_cast<uint8_t*>(calloc(count / 8, 1));
    uint64_t* rows = static_cast<uint64_t*>(calloc(count, 8));
    for (uint32_t i = 0; i < count; i++) slots[i] = reinterpret_cast<uint64_t>(&rows[i]);
    MapHead* m_ui = make_map(ui, 4096);
    rows[3] = reinterpret_cast<uint64_t>(m_ui), there[0] |= 1 << 3;
    struct { uint32_t unused, files; uint64_t names; } table = {0, 1, 0};
    uint64_t names[1] = {uint64_t{3} << 32};
    table.names = reinterpret_cast<uint64_t>(names);
    uint64_t tables[1] = {reinterpret_cast<uint64_t>(&table)};
    uint64_t list[1] = {0};
    auto put32 = [&](uint32_t o, uint32_t v) { memcpy(store + o, &v, 4); };
    auto put64 = [&](uint32_t o, uint64_t v) { memcpy(store + o, &v, 8); };
    put32(0x08, 0), put64(0x38, reinterpret_cast<uint64_t>(slots)), put32(0x40, 8), put32(0x44, count), put64(0x58, reinterpret_cast<uint64_t>(there));
    put64(0xF8, reinterpret_cast<uint64_t>(tables)), put32(0x114, 1), put64(0x118, reinterpret_cast<uint64_t>(list));
    vp::pe::texts_install({reinterpret_cast<uint64_t>(store), reinterpret_cast<uint64_t>(&lock), reinterpret_cast<uint64_t>(&lock)}, [](const char* l) { printf("log: %s\n", l); });

    auto log = [](const char* l) { printf("pack: %s\n", l); };
    for (int i = 0; i < 2000 && vp::pe::langpack_state() != vp::pe::Pack::On; i++) vp::pe::langpack_frame(log, log);
    assert(vp::pe::langpack_state() == vp::pe::Pack::On);
    for (int i = 0; i < 50; i++) vp::pe::langpack_frame(log, log);  // whole first pass and some slow ones
    uint32_t which = 0;
    assert(changed(m_ui, &which) == 0);  // no UI text is in the pack: all keep the game's entry

    // the dialogue table with the one label streams in
    MapHead* m_talk = make_map(talk, 32);
    rows[20] = reinterpret_cast<uint64_t>(m_talk), there[2] |= 1 << 4;
    for (int i = 0; i < 50; i++) vp::pe::langpack_frame(log, log);
    assert(changed(m_talk, &which) == 1 && which == wanted);
    assert(changed(m_ui, &which) == 0);
    printf("swapped %u\n", vp::pe::langpack_swapped());
    assert(vp::pe::langpack_swapped() == 1);
    // what the game reads from our entry: its text
    const void* e = vp::pe::langpack_entry(wanted);
    using Get = bool (*)(const void*, int, uint8_t*);
    uint8_t record[0x40] = {};
    assert(e && reinterpret_cast<Get>((*static_cast<const uint64_t* const*>(e))[2])(e, 0, record));
    const char* got;
    memcpy(&got, record + 0x18, sizeof got);
    assert(!strcmp(got, text) && !vp::pe::langpack_entry(ui[0]));
    puts("ok");
}
