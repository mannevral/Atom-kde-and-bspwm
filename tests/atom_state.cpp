#include "../atom/state.hpp"

#include <cassert>
#include <memory>

using Json = std::unique_ptr<json_object, decltype(&json_object_put)>;

Json snapshot() {
    return Json(json_tokener_parse(R"({
        "tokens": ["Atom:first", "Atom:second"],
        "palette": {
            "background": "#101010", "accent": "#abcdef",
            "cool": "#012345", "foreground": "#ffffff"
        },
        "nodeColors": {"Atom:first": "#ff8844", "Atom:second": "cool"},
        "epochMs": 1792750000000, "ownerPid": 123, "reduced": false
    })"),
                json_object_put);
}

int main() {
    auto valid = snapshot();
    auto initial = AtomState::parse(valid.get());
    assert(initial && initial->tokens.size() == 2);
    assert(initial->palette[4] == initial->palette[1]);
    assert(initial->nodeColors.at("Atom:first") == "#ff8844");
    assert(!AtomState::parse(nullptr));

    for (const char* bad : {"#12345z", "1234567", "#123456junk", "#12 456", "#12345"})
        assert(!AtomState::hexColor(bad));
    assert(AtomState::hexColor("#aBcDeF"));

    // A good first role followed by a bad one cannot partially change the
    // snapshot that the compositor is currently using.
    auto broken = snapshot();
    auto* palette = AtomState::member(broken.get(), "palette");
    json_object_object_add(palette, "background", json_object_new_string("#998877"));
    json_object_object_add(palette, "foreground", json_object_new_string("#12345z"));
    if (auto update = AtomState::parse(broken.get()))
        initial = update;
    assert(initial->palette[0] == (AtomState::Color{16, 16, 16}));

    for (const char* bad : {"null", "[null]", "[1]", "[\"wrong-prefix\"]", "{}"}) {
        auto root = snapshot();
        json_object_object_add(root.get(), "tokens", json_tokener_parse(bad));
        assert(!AtomState::parse(root.get()));
    }
    auto crowded = snapshot();
    auto* list = AtomState::member(crowded.get(), "tokens");
    for (int i = 0; i < 16; ++i)
        json_object_array_add(list, json_object_new_string("Atom:extra"));
    assert(!AtomState::parse(crowded.get()));

    for (const char* bad : {"0", "-1", "true", "\"123\"", "9223372036854775807"}) {
        auto root = snapshot();
        json_object_object_add(root.get(), "ownerPid", json_tokener_parse(bad));
        assert(!AtomState::parse(root.get()));
    }
    for (const char* field : {"epochMs", "reduced", "palette", "tokens"}) {
        auto root = snapshot();
        json_object_object_del(root.get(), field);
        assert(!AtomState::parse(root.get()));
    }
    auto badColor = snapshot();
    json_object_object_add(AtomState::member(badColor.get(), "nodeColors"), "Atom:first",
                           json_object_new_int(7));
    assert(!AtomState::parse(badColor.get()));
}
