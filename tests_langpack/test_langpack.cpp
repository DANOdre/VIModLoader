// Host test of the language pack: g++ -std=c++17 -DVP_LANGPACK_TEST -pthread test_langpack.cpp ../port/pe/langpack.cpp
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <thread>
#include <vector>
#include "../port/pe/langpack.h"

namespace vp { namespace pe { void langpack_test_memory(const char* data, uint64_t size); } }
using namespace vp::pe;

// What the game does with an entry: call slot 2 of its methods, which writes the text pointer at record + 0x18.
static const char* game_reads(const void* entry) {
    using Get = bool (*)(const void*, int, uint8_t*);
    const uint64_t* methods = *static_cast<const uint64_t* const*>(entry);
    uint8_t record[0x40] = {};
    if (!reinterpret_cast<Get>(methods[2])(entry, 0, record)) return nullptr;
    const char* text;
    memcpy(&text, record + 0x18, sizeof text);
    return text;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    FILE* f = fopen(argv[1], "rb");
    assert(f);
    std::vector<char> data;
    char part[1 << 16];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) > 0;) data.insert(data.end(), part, part + n);
    fclose(f);
    const uint32_t hashes[] = {1, 5, 9};
    assert(langpack_index(hashes, 3, 5) == 1 && langpack_index(hashes, 3, 9) == 2 && langpack_index(hashes, 3, 4) == -1 && langpack_index(hashes, 3, 10) == -1);
    PackHead h{kPackMagic, kPackVersion, 2, 10};
    assert(langpack_head_good(h, 16 + 16 + 10) && !langpack_head_good(h, 16 + 16 + 9));
    h.version = 2;
    assert(!langpack_head_good(h, 16 + 16 + 10));
    const PackHead huge{kPackMagic, kPackVersion, 1, 0xFFFFFFFFu}, empty{kPackMagic, kPackVersion, 1, 0};
    assert(!langpack_head_good(huge, 16 + 8 + 0xFFFFFFFFull) && !langpack_head_good(empty, 16 + 8));

    assert(!langpack_on() && !langpack_entry(0x1F786862));
    assert(!langpack_install(nullptr));  // no file yet: not given up, tried again later
    langpack_test_memory(data.data(), data.size());
    assert(langpack_install([](const char* line) { printf("log: %s\n", line); }));
    assert(strstr(langpack_status(), "579458 texts"));
    langpack_not_found();  // must not override a pack that loaded
    assert(langpack_on() && strstr(langpack_status(), "texts"));
    const void* a = langpack_entry(0x1F786862);
    assert(a && !strcmp(game_reads(a), "Navštiv nový dům Andy"));
    assert(langpack_entry(0x1F786862) == a && !strcmp(game_reads(langpack_entry(0xA48DCBD9)), "Zatím čau"));
    assert(!langpack_entry(0x12345678) && !langpack_entry(0));
    // Every label of the pack, from 8 threads at once, gives its own text.
    const uint32_t count = *reinterpret_cast<const uint32_t*>(data.data() + 8);
    const uint32_t* first = reinterpret_cast<const uint32_t*>(data.data() + 16);
    const uint32_t* offsets = first + count;
    const char* texts = data.data() + 16 + 8ull * count;
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; t++)
        threads.emplace_back([=] {
            for (uint32_t i = t; i < count; i += 8) {
                const void* e = langpack_entry(first[i]);
                assert(e && !strcmp(game_reads(e), texts + offsets[i]));
            }
        });
    for (auto& t : threads) t.join();
    printf("ok: %u labels, 8 threads\n", count);
    return 0;
}
