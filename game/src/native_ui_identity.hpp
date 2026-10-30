#pragma once
#include <cstdint>
namespace eos::native_ui {
struct Key {
    uint64_t session=0,scene=0,generation=0;
    uint8_t screen=0,slot=0;
    bool operator==(const Key&) const = default;
};
}
