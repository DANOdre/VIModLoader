#pragma once
#include <stdint.h>

namespace vp {
namespace pe {

struct TextStore { uint64_t at, take, leave; };
enum class Texts { None, Empty, There };

void texts_install(const TextStore& store, void (*log)(const char*));
Texts texts_state();
bool text_put(uint32_t hash, const void* entry);
bool text_drop(uint32_t hash);
bool texts_changed();
// The hash the game keeps a text under when it asks for a variant of it; the same hash when there is none.
uint32_t text_real(uint32_t hash);
// For every text the game has loaded, puts entry_for(hash) in its place when that is not null. Nothing to undo:
// this is for translations, which stay. Returns how many texts were changed, or -1 when the tables can't be written.
int64_t texts_translate(const void* (*entry_for)(uint32_t hash));
// What the last texts_translate saw, for the log.
struct TranslateSeen { uint32_t maps, good, writable; uint64_t seats, known, changed; };
TranslateSeen texts_translate_seen();

}
}
