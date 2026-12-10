// The start screen's Co-op window (docs/COOP.md step 6): the relay and the address or room code, Host and Join.
#pragma once

#include <memory>

#include "document.hpp"

namespace ui {

std::unique_ptr<Document> make_coop_window();

}  // namespace ui
