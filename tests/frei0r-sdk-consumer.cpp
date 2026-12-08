// An external consumer uses installed headers and freej.pc only.
#include <context.h>
#include <generator_layer.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>

struct Input : Layer { void *feed() override { return nullptr; } };

int main() {
    Context env;
    Input input;
    GeneratorLayer source;
    if (!input.init(16, 8, 32) || !source.init(16, 8, 32)) return 1;
    source.register_generators(&env.generators);
    if (!source.open("onecol0r")) return 2;
    double color[] = {1.0, 0.5, 0.25};
    if (!source.parameters->pick(1)->set(color) || !source.set_parameter(1)) return 3;
    auto *prototype = env.filters.search("Invert0r");
    if (!prototype) return 4;
    std::unique_ptr<FilterInstance> invert(prototype->apply(&input));
    if (!invert) return 5;
    auto *frame = invert->process(0.125, static_cast<uint32_t *>(source.feed()));
    const std::array<unsigned char, 4> expected{192, 128, 0, 255};
    for (unsigned i = 0; i < 128; ++i)
        if (std::memcmp(frame + i, expected.data(), expected.size())) return 6;
    std::puts("installed bundle Invert0r: 128 BGRA pixels verified");
}
