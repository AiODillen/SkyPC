// The start screen's Co-op window (docs/COOP.md step 6): the mode, the host's address, Host and Join (by address;
// over the internet: the Online window).
#pragma once

#include <memory>

#include "document.hpp"

namespace ui {

std::unique_ptr<Document> make_coop_window();

}  // namespace ui
