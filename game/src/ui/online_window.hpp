// The Online window (start screen and F1 menu): the account, friends, the party finder, the player's own game and the
// `net.*` settings of the SkyPC online service. It only reads snapshots and posts commands (online_app.hpp); nothing here
// waits for the network. Tags, names and server messages are other people's text: they are cleaned (online_text.hpp) and
// put into text nodes, never into RML.
#pragma once

#include <memory>

#include "document.hpp"

namespace ui {

std::unique_ptr<Document> make_online_window();

}  // namespace ui
