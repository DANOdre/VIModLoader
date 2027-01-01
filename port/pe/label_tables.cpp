#include "label_tables.h"

#include <stdio.h>
#include <string.h>

#include "../rt/host_api.h"

namespace vp {
namespace pe {
namespace {

constexpr uint64_t kBase = 0x08, kSlots = 0x38, kStep = 0x40, kCount = 0x44, kThere = 0x58, kTables = 0xF8, kLoaded = 0x114, kList = 0x118, kLock = 0x130,
                   kKinds = 0x160, kKindRows = 0x168, kKindMask = 0x170;
constexpr uint32_t kIndex = 0x3FFFFF, kNoHandle = 0x0FFFFFFF;
constexpr uint32_t kMaps = 1024, kChanges = 2048, kMostGroups = 1u << 16, kMostList = 4096, kMostStep = 4096, kMostSlots = 1u << 20, kSayMost = 400;
constexpr uint8_t kFree = 0x80;
constexpr uint32_t kSeats = 16;
constexpr int kLookedEachFrame = 4;

struct Group { uint8_t mark[kSeats]; struct { uint32_t hash, unused; uint64_t entry; } seat[kSeats]; };
static_assert(sizeof(Group) == 0x110, "un grupo del juego");
struct KindGroup { uint8_t mark[kSeats]; struct { uint32_t hash, unused; uint64_t options; uint16_t count, unused2[3]; } seat[kSeats]; };
static_assert(sizeof(KindGroup) == 0x190, "un grupo del juego");

struct Map { uint64_t at; Group* groups; uint32_t count; bool good, listed; uint32_t swept; bool done; uint32_t texts, changed; bool open; };
struct Change { uint32_t hash; uint8_t was; uint8_t* mark; uint64_t* place; uint64_t theirs, ours, map; };

TextStore g_store;
void (*g_log)(const char*);
Map g_maps[kMaps];
uint32_t g_map_count, g_mask;
uint64_t g_print;
Change g_changes[kChanges];
uint32_t g_change_count, g_next_look;
bool g_refused, g_told, g_changed;
uint32_t g_generation;
uint32_t g_said;
Map g_before[kMaps];

// host_readable asks the kernel on almost every call (its cache lasts 1 ms); the game's heaps stay mapped, so remember them.
struct Known { uint64_t begin, end; bool read, write; };
constexpr int kKnown = 256;  // rows and tables sit in many heap regions; a small cache thrashes and asks the kernel each frame
Known g_known[kKnown];
int g_known_count, g_known_next;
bool fast(uint64_t p, uint64_t n, bool write) {
    if (!n || p + n < p) return false;
    for (uint64_t at = p; at < p + n;) {
        const Known* k = nullptr;
        for (int i = 0; i < g_known_count && !k; i++)
            if (at >= g_known[i].begin && at < g_known[i].end) k = &g_known[i];
        if (!k) {
            const HostRegion r = host_region_now(at);
            if (!r.exists || at < r.begin || at >= r.end) return false;
            g_known[g_known_next] = {r.begin, r.end, r.readable, r.writable};
            k = &g_known[g_known_next];
            g_known_next = (g_known_next + 1) % kKnown, g_known_count += g_known_count < kKnown;
        }
        if (!(write ? k->write : k->read)) return false;
        at = k->end;
    }
    return true;
}

template <class T> T at(uint64_t p) { T v; memcpy(&v, reinterpret_cast<const void*>(p), sizeof v); return v; }
bool pointer(uint64_t p) { return p >= 0x10000 && !(p >> 47); }

struct Hold {
    Hold() { reinterpret_cast<void (*)(uint64_t)>(g_store.take)(g_store.at + kLock); }
    ~Hold() { reinterpret_cast<void (*)(uint64_t)>(g_store.leave)(g_store.at + kLock); }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
};

void refuse(const char* why) {
    if (!g_refused && g_log) g_log(why);
    g_refused = true;
}

struct Seen { uint64_t print; uint32_t count; bool odd; };
template <class Each> Seen walk(Each each) {
    Seen seen = {0, 0, false};
    const uint32_t loaded = at<uint32_t>(g_store.at + kLoaded), count = at<uint32_t>(g_store.at + kCount), step = at<uint32_t>(g_store.at + kStep),
                   base = at<uint32_t>(g_store.at + kBase) & kIndex;
    const uint64_t list = at<uint64_t>(g_store.at + kList), tables = at<uint64_t>(g_store.at + kTables), slots = at<uint64_t>(g_store.at + kSlots),
                   there = at<uint64_t>(g_store.at + kThere);
    if (!loaded) return seen;
    if (loaded > kMostList || !count || count > kIndex || step < sizeof(uint64_t) || step > kMostStep || !pointer(list) || !pointer(tables) || !pointer(slots) || !pointer(there)) {
        seen.odd = true;
        return seen;
    }
    for (uint32_t i = 0; i < loaded; i++) {
        const uint64_t table = at<uint64_t>(tables + (at<uint64_t>(list + i * 8ull) >> 32) * 8);
        if (!pointer(table)) continue;
        const uint32_t files = at<uint32_t>(table + 4);
        const uint64_t names = at<uint64_t>(table + 8);
        if (!files || files > kMostList || !pointer(names)) continue;
        for (uint32_t k = 0; k < files; k++) {
            const uint32_t handle = at<uint32_t>(names + k * 8ull + 4), n = (handle - base) & kIndex;
            if ((handle & kNoHandle) == kNoHandle || n >= count || !(at<uint8_t>(there + n / 8) >> (n % 8) & 1)) continue;
            const uint64_t row = at<uint64_t>(slots + uint64_t{n} * step), map = pointer(row) ? at<uint64_t>(row) : 0;
            if (!pointer(map)) continue;
            const uint32_t groups = at<uint32_t>(map);
            const uint64_t first = at<uint64_t>(map + 8);
            if (!groups || !pointer(first)) continue;
            seen.count++, seen.print += (map ^ first << 7 ^ groups) * 0x9E3779B97F4A7C15ull;
            each(Map{map, reinterpret_cast<Group*>(first), groups, false, true, 0, false, 0, 0, false});
        }
    }
    // Dialogue tables are streamed into this module's slots without a listed block, so also visit every present slot.
    const uint32_t bytes = (count + 7) / 8;
    if (count > kMostSlots || !fast(there, bytes, false)) return seen;
    for (uint32_t b = 0; b < bytes; b++) {
        const uint8_t bits = at<uint8_t>(there + b);
        for (uint32_t k = 0; bits && k < 8; k++) {
            const uint32_t n = b * 8 + k;
            if (!(bits >> k & 1) || n >= count) continue;
            // A slot can be half streamed in: check every hop before reading it.
            const uint64_t place = slots + uint64_t{n} * step;
            const uint64_t row = fast(place, 8, false) ? at<uint64_t>(place) : 0, map = pointer(row) && fast(row, 8, false) ? at<uint64_t>(row) : 0;
            if (!pointer(map) || !fast(map, 16, false)) continue;
            const uint32_t groups = at<uint32_t>(map);
            const uint64_t first = at<uint64_t>(map + 8);
            if (!groups || !pointer(first)) continue;
            seen.count++, seen.print += (map ^ first << 7 ^ groups) * 0x9E3779B97F4A7C15ull;
            each(Map{map, reinterpret_cast<Group*>(first), groups, false, false, 0, false, 0, 0, false});
        }
    }
    return seen;
}

bool good(const Map& m) {
    if (m.count > kMostGroups || (m.count & (m.count - 1)) || !fast(reinterpret_cast<uint64_t>(m.groups), uint64_t{m.count} * sizeof(Group), false)) return false;
    bool open = false;
    int used = 0;
    for (uint32_t g = 0; g < m.count && (!open || !used); g++)
        for (uint32_t s = 0; s < kSeats; s++) {
            const uint8_t mark = m.groups[g].mark[s];
            open |= mark == kFree;
            if (mark < kFree && (used++, (m.groups[g].seat[s].hash & 0x7F) != mark)) return false;
        }
    return open;
}

uint64_t* find(const Map& m, uint32_t hash) {
    for (uint32_t n = 0, g = hash >> 7 & (m.count - 1); n < m.count; n++, g = (g + 1) & (m.count - 1)) {
        bool last = false;
        for (uint32_t s = 0; s < kSeats; s++) {
            if (m.groups[g].mark[s] == (hash & 0x7F) && m.groups[g].seat[s].hash == hash) return &m.groups[g].seat[s].entry;
            last |= m.groups[g].mark[s] == kFree;
        }
        if (last) return nullptr;
    }
    return nullptr;
}

uint32_t real_hash(uint32_t hash) {
    const uint32_t count = at<uint32_t>(g_store.at + kKinds), mask = at<uint32_t>(g_store.at + kKindMask);
    const auto* const groups = at<const KindGroup*>(g_store.at + kKindRows);
    if (!count || count > kMostGroups || (count & (count - 1)) || !pointer(reinterpret_cast<uint64_t>(groups))) return hash;
    for (uint32_t n = 0, g = hash >> 7 & (count - 1); n < count; n++, g = (g + 1) & (count - 1)) {
        bool last = false;
        for (uint32_t s = 0; s < kSeats; s++) {
            last |= groups[g].mark[s] == kFree;
            if (groups[g].mark[s] != (hash & 0x7F) || groups[g].seat[s].hash != hash) continue;
            for (uint32_t k = 0; k < groups[g].seat[s].count && pointer(groups[g].seat[s].options); k++) {
                const uint32_t other = at<uint32_t>(groups[g].seat[s].options + k * 8ull), when = at<uint32_t>(groups[g].seat[s].options + k * 8ull + 4);
                if (other && !(when & ~mask)) return other;
            }
            return hash;
        }
        if (last) break;
    }
    return hash;
}

bool still(const Change& c) {
    for (uint32_t i = 0; i < g_map_count; i++)
        if (g_maps[i].at == c.map && g_maps[i].good) {
            const uint64_t from = reinterpret_cast<uint64_t>(g_maps[i].groups), place = reinterpret_cast<uint64_t>(c.place);
            return place >= from && place - from < uint64_t{g_maps[i].count} * sizeof(Group) && __atomic_load_n(c.place, __ATOMIC_RELAXED) == c.ours;
        }
    return false;
}
void undo(const Change& c) {
    if (c.mark) __atomic_store_n(c.mark, c.was, __ATOMIC_RELEASE);
    else __atomic_store_n(c.place, c.theirs, __ATOMIC_RELEASE);
}

bool look() {
    const Seen now = walk([](const Map&) {});
    const uint32_t mask = at<uint32_t>(g_store.at + kKindMask);
    if (now.odd) return refuse("textos del juego: no son como se espera, se quedan los suyos"), false;
    if (now.print == g_print && mask == g_mask) return false;
    g_changed = true, g_generation++;
    static uint32_t before;
    before = g_map_count;
    memcpy(g_before, g_maps, sizeof(Map) * before);
    g_map_count = 0;
    walk([](Map m) {
        for (uint32_t i = 0; i < g_map_count; i++)
            if (g_maps[i].at == m.at) return;
        if (g_map_count >= kMaps) return;
        // A table already translated keeps its progress; only new ones are swept again.
        for (uint32_t i = 0; i < before; i++)
            if (g_before[i].at == m.at && g_before[i].groups == m.groups && g_before[i].count == m.count) {
                m.good = g_before[i].good, m.swept = g_before[i].swept, m.done = g_before[i].done, m.open = g_before[i].open;
                return void(g_maps[g_map_count++] = m);
            }
        // Asking the kernel costs about a millisecond on the console: only new tables are asked, once.
        m.good = good(m), m.open = m.good && host_writable(reinterpret_cast<uint64_t>(m.groups), sizeof(Group));
        g_maps[g_map_count++] = m;
    });
    uint32_t left = 0;
    for (uint32_t i = 0; i < g_change_count; i++)
        if (still(g_changes[i])) g_changes[left++] = g_changes[i];
    g_change_count = left;
    if (mask != g_mask) {
        while (g_change_count) undo(g_changes[--g_change_count]);
    }
    g_print = now.print, g_mask = mask;
    uint32_t usable = 0, open = 0;
    for (uint32_t i = 0; i < g_map_count; i++)
        if (g_maps[i].good) usable++, open += g_maps[i].open;
    if (now.count && !usable) refuse("textos del juego: sus indices no son como se espera, se quedan los suyos");
    if (usable && !open) refuse("textos del juego: no se dejan escribir");
    if (open && !g_told && g_log) {
        char line[128];
        snprintf(line, sizeof line, "textos del juego: %u ficheros cargados, %u con el indice conocido y %u que se dejan escribir", g_map_count, usable, open);
        g_log(line), g_told = true;
    }
    if (g_log && g_said < kSayMost) {
        uint32_t listed = 0, other = 0;
        uint64_t texts = 0;
        for (uint32_t i = 0; i < g_map_count; i++)
            if (g_maps[i].good) (g_maps[i].listed ? listed : other)++, texts += g_maps[i].count;
        char line[160];
        snprintf(line, sizeof line, "textos del juego: %u en la lista, %u fuera de ella, %llu grupos", listed, other, static_cast<unsigned long long>(texts));
        g_log(line), g_said++;
    }
    return true;
}

bool note(const Change& c) { return g_change_count < kChanges && (g_changes[g_change_count++] = c, true); }

bool replace(const Map& m, uint32_t hash, uint64_t* place, uint64_t ours) {
    const uint64_t theirs = *place;
    if (theirs == ours) return true;
    if (!host_writable(reinterpret_cast<uint64_t>(place), sizeof *place) || !note({hash, 0, nullptr, place, theirs, ours, m.at})) return false;
    __atomic_store_n(place, ours, __ATOMIC_RELEASE);
    return true;
}
bool insert(const Map& m, uint32_t hash, uint32_t real, uint64_t ours) {
    for (uint32_t n = 0, g = real >> 7 & (m.count - 1); n < m.count; n++, g = (g + 1) & (m.count - 1)) {
        Group& group = m.groups[g];
        int open = 0, seat = -1;
        for (uint32_t s = 0; s < kSeats; s++) {
            open += group.mark[s] == kFree;
            if (group.mark[s] >= kFree && (seat < 0 || group.mark[seat] == kFree)) seat = static_cast<int>(s);
        }
        if (seat < 0) continue;
        if (group.mark[seat] == kFree && open < 2) return false;
        auto& s = group.seat[seat];
        if (!host_writable(reinterpret_cast<uint64_t>(&group), sizeof group) || !note({hash, group.mark[seat], &group.mark[seat], &s.entry, 0, ours, m.at})) return false;
        s.hash = real, s.entry = ours;
        __atomic_store_n(&group.mark[seat], static_cast<uint8_t>(real & 0x7F), __ATOMIC_RELEASE);
        return true;
    }
    return false;
}
void drop(uint32_t hash) {
    uint32_t left = 0;
    for (uint32_t i = 0; i < g_change_count; i++) {
        if (g_changes[i].hash != hash) g_changes[left++] = g_changes[i];
        else if (still(g_changes[i])) undo(g_changes[i]);
    }
    g_change_count = left;
}

}

void texts_install(const TextStore& store, void (*log)(const char*)) {
    g_store = store, g_log = log;
    g_map_count = g_mask = g_change_count = g_next_look = 0, g_print = 0;
    g_refused = g_told = g_changed = false;
    g_said = 0, g_known_count = g_known_next = 0;
}

Texts texts_state() {
    if (g_refused || !g_store.at || !g_store.take || !g_store.leave) return Texts::None;
    if (!g_map_count) {
        const Hold hold;
        look();
    }
    return g_refused ? Texts::None : g_map_count ? Texts::There : Texts::Empty;
}

bool text_put(uint32_t hash, const void* entry) {
    if (!hash || texts_state() != Texts::There) return false;
    const Hold hold;
    const uint64_t ours = reinterpret_cast<uint64_t>(entry);
    const uint32_t real = real_hash(hash);
    bool there = false, failed = false;
    for (uint32_t i = 0; i < g_map_count; i++) {
        uint64_t* const place = g_maps[i].good ? find(g_maps[i], real) : nullptr;
        if (place) there = true, failed |= !replace(g_maps[i], hash, place, ours);
    }
    if (failed) return drop(hash), false;
    if (there) return true;
    const Map* most = nullptr;
    for (uint32_t i = 0; i < g_map_count; i++)
        if (g_maps[i].good && (!most || g_maps[i].count > most->count)) most = &g_maps[i];
    if (most && insert(*most, hash, real, ours)) return true;
    for (uint32_t i = 0; i < g_map_count; i++)
        if (g_maps[i].good && &g_maps[i] != most && insert(g_maps[i], hash, real, ours)) return true;
    return false;
}

bool text_drop(uint32_t hash) {
    if (texts_state() != Texts::There) return false;
    const Hold hold;
    return drop(hash), true;
}

bool texts_changed() {
    if (g_refused || !g_store.at) return false;
    const Hold hold;
    look();
    if (g_refused || !g_map_count) return false;
    if (g_changed) return g_changed = false, true;
    for (int i = 0; i < kLookedEachFrame && g_change_count; i++) {
        if (++g_next_look >= g_change_count) g_next_look = 0;
        if (still(g_changes[g_next_look])) continue;
        g_changes[g_next_look] = g_changes[--g_change_count];
        return true;
    }
    return false;
}

bool texts_sweep(uint32_t* cursor, uint32_t groups, uint64_t (*pick)(uint32_t hash, uint64_t now)) {
    if (texts_state() != Texts::There) return false;
    const Hold hold;  // the tables were looked at by texts_sweep_new this frame
    uint64_t total = 0;
    for (uint32_t i = 0; i < g_map_count; i++) total += g_maps[i].good ? g_maps[i].count : 0;
    if (!total) return false;
    if (*cursor >= total) *cursor = 0;
    uint64_t from = 0;
    for (uint32_t i = 0; i < g_map_count && groups; i++) {
        const Map& m = g_maps[i];
        if (!m.good) continue;
        if (*cursor >= from + m.count) { from += m.count; continue; }
        const uint32_t first = static_cast<uint32_t>(*cursor - from), n = m.count - first < groups ? m.count - first : groups;
        if (fast(reinterpret_cast<uint64_t>(m.groups + first), uint64_t{n} * sizeof(Group), true))
            for (uint32_t g = first; g < first + n; g++)
                for (uint32_t s = 0; s < kSeats; s++) {
                    if (m.groups[g].mark[s] >= kFree) continue;
                    uint64_t* const place = &m.groups[g].seat[s].entry;
                    const uint64_t now = __atomic_load_n(place, __ATOMIC_RELAXED), want = pick(m.groups[g].seat[s].hash, now);
                    if (want && want != now) __atomic_store_n(place, want, __ATOMIC_RELEASE);
                }
        *cursor += n, groups -= n, from += m.count;
    }
    if (*cursor < total) return false;
    *cursor = 0;
    return true;
}

bool texts_sweep_new(uint32_t groups, uint64_t (*pick)(uint32_t hash, uint64_t now)) {
    if (texts_state() != Texts::There) return false;
    const Hold hold;
    look();
    bool left = false;
    for (uint32_t i = 0; i < g_map_count; i++) {
        Map& m = g_maps[i];
        if (!m.good || m.done) continue;
        if (!groups) { left = true; continue; }
        const uint32_t n = m.count - m.swept < groups ? m.count - m.swept : groups;
        if (!fast(reinterpret_cast<uint64_t>(m.groups + m.swept), uint64_t{n} * sizeof(Group), true)) { m.done = true; continue; }
        for (uint32_t g = m.swept; g < m.swept + n; g++)
            for (uint32_t s = 0; s < kSeats; s++) {
                if (m.groups[g].mark[s] >= kFree) continue;
                uint64_t* const place = &m.groups[g].seat[s].entry;
                const uint64_t now = __atomic_load_n(place, __ATOMIC_RELAXED), want = pick(m.groups[g].seat[s].hash, now);
                m.texts++;
                if (want && want != now) __atomic_store_n(place, want, __ATOMIC_RELEASE), m.changed++;
            }
        m.swept += n, groups -= n;
        if (m.swept < m.count) { left = true; continue; }
        m.done = true;
        // Tables the game adds to its list later (menus, settings) are logged too, so a log shows where a text went.
        if (g_log && g_said < kSayMost) {
            char line[128];
            snprintf(line, sizeof line, "textos del juego: tabla %s puesta, %u textos, %u en checo", m.listed ? "de la lista" : "fuera de la lista", m.texts, m.changed);
            g_log(line), g_said++;
        }
    }
    return !left;
}

uint32_t texts_generation() { return g_generation; }

}
}
