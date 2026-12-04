// The scene-input token guard.
//
// This exists because the guard was rewritten during a bounds pass and inverted:
// it went from a depth bound to an inline wraparound test that was true for
// every unsigned value, so it rejected every scene input. Nothing downstream
// could see that - the rejection log keeps only its first eight entries and the
// counters are written at capture teardown, which the resulting empty packet
// stream prevents from ever being reached.
#include "native_renderer/title_scene_token.h"
#include <iostream>
using namespace thps::native_renderer;
namespace {
uint32_t failed=0,cases=0;
void check(bool ok,const char* label) {
    ++cases;
    if(!ok){++failed;std::cerr<<"FAIL "<<label<<'\n';}
}
// The form the guard replaced, kept so the counter-example is executable rather
// than a comment. It is the assertion `token+1u >= token`.
bool previous_form(uint32_t current) noexcept { return current+1u>=current; }
}
int main() {
    // A fresh run starts here. The previous form rejects this, which is the
    // whole bug: it made the first scene input of every run impossible.
    check(!scene_input_token_exhausted(0),"a fresh counter is not exhausted");
    check(previous_form(0),"counter-example: the previous form rejects a fresh counter");

    // Ordinary values, including the bound the guard used to carry before it was
    // raised. Every one of these must be admitted.
    for(uint32_t value:{1u,2u,4096u,32767u,32768u,1u<<20,0xFFFFFFFEu})
        check(!scene_input_token_exhausted(value),"ordinary counter value is admitted");

    // The wrap itself is the only refusal, and the previous form is the exact
    // inverse of that: it refuses every value below the wrap and admits the one
    // value that must not be reused.
    check(scene_input_token_exhausted(0xFFFFFFFFu),"the wrap is refused");
    check(!previous_form(0xFFFFFFFFu),"counter-example: the previous form admits the wrap");
    check(previous_form(0xFFFFFFFEu),"counter-example: the previous form refuses the value before it");
    if(failed)std::cerr<<failed<<" of "<<cases<<" failed\n";
    return failed?1:0;
}
