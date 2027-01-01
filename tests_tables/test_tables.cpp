// PC self-check of label_tables.cpp: listed and unlisted (streamed) tables, new tables swept first and whole.
// Build: clang++ -std=c++17 -I port tests_tables/test_tables.cpp port/pe/label_tables.cpp -o /tmp/tt && /tmp/tt
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "../port/pe/label_tables.h"
#include "../port/rt/host_api.h"

namespace vp {
bool host_readable(uint64_t, uint64_t) { return true; }
int g_writable_asks;  // each ask is a kernel call (about 1 ms) on the console
bool host_writable(uint64_t, uint64_t) { return ++g_writable_asks, true; }
HostRegion host_region_now(uint64_t at) { return {at & ~0xFFFull, (at & ~0xFFFull) + (1ull << 40), true, true, true}; }
}
static void lock(uint64_t) {}

struct Seat { uint32_t hash, unused; uint64_t entry; };
struct Group { uint8_t mark[16]; Seat seat[16]; };
struct MapHead { uint32_t groups, pad; Group* first; };

static MapHead* make_map(const std::vector<uint32_t>& hashes, uint32_t ngroups) {
    Group* g = static_cast<Group*>(calloc(ngroups, sizeof(Group)));
    for (uint32_t i = 0; i < ngroups; i++) memset(g[i].mark, 0x80, 16);
    for (uint32_t h : hashes) {
        for (uint32_t n = 0, k = h >> 7 & (ngroups - 1);; n++, k = (k + 1) & (ngroups - 1)) {
            int s = -1;
            for (int j = 0; j < 16; j++) if (g[k].mark[j] == 0x80) { s = j; break; }
            if (s < 0) continue;
            g[k].mark[s] = h & 0x7F, g[k].seat[s] = {h, 0, 0x1111};
            break;
        }
    }
    MapHead* m = static_cast<MapHead*>(calloc(1, sizeof(MapHead)));
    m->groups = ngroups, m->first = g;
    return m;
}
static uint64_t entry_of(MapHead* m, uint32_t h) {
    for (uint32_t k = 0; k < m->groups; k++) for (int j = 0; j < 16; j++) if (m->first[k].mark[j] < 0x80 && m->first[k].seat[j].hash == h) return m->first[k].seat[j].entry;
    return 0;
}

static int g_picks;
static uint64_t pick(uint32_t hash, uint64_t) { g_picks++; return 0x9000 + hash; }

int main() {
    uint8_t* store = static_cast<uint8_t*>(calloc(1, 0x200));
    const uint32_t count = 64;
    uint64_t* slots = static_cast<uint64_t*>(calloc(count, 8));
    uint8_t* there = static_cast<uint8_t*>(calloc(count / 8, 1));
    uint64_t* rows = static_cast<uint64_t*>(calloc(count, 8));
    for (uint32_t i = 0; i < count; i++) slots[i] = reinterpret_cast<uint64_t>(&rows[i]);
    // listed table in slot 3 (the UI), 4096 groups
    std::vector<uint32_t> ui;
    for (uint32_t i = 1; i <= 3000; i++) ui.push_back(i * 2654435761u | 1);
    MapHead* m_ui = make_map(ui, 4096);
    rows[3] = reinterpret_cast<uint64_t>(m_ui), there[0] |= 1 << 3;
    struct { uint32_t unused, files; uint64_t names; } table = {0, 1, 0};
    uint64_t names[1] = {uint64_t{3} << 32};
    table.names = reinterpret_cast<uint64_t>(names);
    uint64_t tables[1] = {reinterpret_cast<uint64_t>(&table)};
    uint64_t list[1] = {0};
    auto put32 = [&](uint32_t off, uint32_t v) { memcpy(store + off, &v, 4); };
    auto put64 = [&](uint32_t off, uint64_t v) { memcpy(store + off, &v, 8); };
    put32(0x08, 0), put64(0x38, reinterpret_cast<uint64_t>(slots)), put32(0x40, 8), put32(0x44, count), put64(0x58, reinterpret_cast<uint64_t>(there));
    put64(0xF8, reinterpret_cast<uint64_t>(tables)), put32(0x114, 1), put64(0x118, reinterpret_cast<uint64_t>(list));
    vp::pe::texts_install({reinterpret_cast<uint64_t>(store), reinterpret_cast<uint64_t>(&lock), reinterpret_cast<uint64_t>(&lock)}, [](const char* l) { printf("log: %s\n", l); });
    assert(vp::pe::texts_state() == vp::pe::Texts::There);

    int calls = 0;
    while (!vp::pe::texts_sweep_new(1024, &pick)) calls++;
    assert(calls == 3 && entry_of(m_ui, ui[0]) == 0x9000 + ui[0] && entry_of(m_ui, ui[2999]) == 0x9000 + ui[2999]);

    // a dialogue table streams into slot 20 without a listed block: swept whole in one call, the UI table not again
    const uint32_t line = 0xD1274CCB;
    MapHead* m_talk = make_map({line, 0x1234567}, 32);
    rows[20] = reinterpret_cast<uint64_t>(m_talk), there[2] |= 1 << 4;
    g_picks = 0;
    assert(vp::pe::texts_sweep_new(1024, &pick));
    assert(entry_of(m_talk, line) == 0x9000 + line && g_picks == 2);

    // it leaves and another comes: still no re-sweep of the old ones
    there[2] &= ~(1 << 4);
    MapHead* m_talk2 = make_map({0xABCDEF1}, 32);
    rows[21] = reinterpret_cast<uint64_t>(m_talk2), there[2] |= 1 << 5;
    g_picks = 0, vp::g_writable_asks = 0;
    assert(vp::pe::texts_sweep_new(1024, &pick) && g_picks == 1 && entry_of(m_talk2, 0xABCDEF1) == 0x9000 + 0xABCDEF1);
    assert(vp::g_writable_asks == 1);  // only the new table is asked whether it can be written, not the UI one again
    // a slot whose row points at nothing is skipped
    there[3] |= 1;
    assert(vp::pe::texts_sweep_new(1024, &pick));
    puts("ok");
}
