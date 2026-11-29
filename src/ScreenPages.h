// CONNECT_GAMEPAD_PAGE=1: a second page at the GamePad's 854x480, drawn in the GamePad's overlay,
// so each screen shows its own layout. Off, one page fills the TV and the GamePad shows it fitted.
// What's here is the part with no engine in it: the switch, each page's address and where input
// goes.

#pragma once

#include "UiPage.h"

#include <cstring>
#include <string>

namespace App {

enum class PageScreen { TV, GamePad };

// The GamePad page's size, the GamePad's screen.
constexpr int kGamePadPageWidth = 854;
constexpr int kGamePadPageHeight = 480;

inline bool gamePadPageOn(const char* value)
{
    return value && !strcmp(value, "1");
}

// A page's address. With the GamePad page on, each page is told the layout for its screen and
// CONNECT_LAYOUT is left out; off, the one page gets what CONNECT_LAYOUT asked for. The TV page
// also gets pad=1, which tells it the GamePad has its own page, so it can leave out what only the
// GamePad uses.
inline std::string screenPageURL(const std::string& base, Present::UiPageOptions ui, bool gamePadPage, PageScreen screen)
{
    if (gamePadPage)
        ui.layout = screen == PageScreen::GamePad ? "gamepad" : "tv";
    std::string query = Present::pageQuery(ui);
    if (gamePadPage && screen == PageScreen::TV)
        query += (query.empty() ? "" : "&") + std::string("pad=1");
    return Present::withQuery(base, query);
}

// Which page an input goes to: the GamePad's own touches, buttons and sticks to the GamePad page
// while it's up, the Wii Remotes and Pro Controllers to the TV page always.
inline PageScreen inputPage(bool gamePadPageUp, bool fromRemote)
{
    return gamePadPageUp && !fromRemote ? PageScreen::GamePad : PageScreen::TV;
}

// Which of the two sets of page controls takes a button: the TV page's (m_remotePad) or the GamePad
// page's (m_pad). m_pad is on the page the GamePad shows, so it only has the GamePad's buttons once
// that page is up; while it loads, the GamePad's input is on the TV page and goes to the TV page's set.
// With no GamePad page m_pad is on the one page.
inline bool usesTvControls(bool gamePadPageExists, bool gamePadPageUp, bool fromRemote)
{
    return gamePadPageExists && (fromRemote || !gamePadPageUp);
}

// How an event's x and y reach the page: through the GamePad page's own screen, through where the
// TV page was fitted on the GamePad, or straight onto the whole TV page, which is where the remotes
// are.
enum class TouchMap { GamePadPage, FittedOnGamePad, WholeTVPage };

inline TouchMap touchMap(bool gamePadPageUp, bool fromRemote)
{
    if (fromRemote)
        return TouchMap::WholeTVPage;
    return gamePadPageUp ? TouchMap::GamePadPage : TouchMap::FittedOnGamePad;
}

} // namespace App
