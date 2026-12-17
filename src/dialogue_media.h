#pragma once

#include <optional>
#include <string>

#include "math/point.h"

class JsonObject;

/**
 * Media (animated webp / gif / png...) shown while an NPC dialogue is open.
 * Declared in the json of a talk_topic response, e.g.
 *   { "text": "Hug her", "play": "data/media/hugs01.webp", "size": "480x360", "align": "center" }
 */
struct talk_media {
    std::string path;                 // relative to the folder you run the game from
    point size = point( 480, 360 );   // bounding box, in screen pixels
    point offset = point_zero;        // extra shift after alignment, in pixels
    std::string align = "center";     // center, left, right, top, bottom, top_left, top_right, bottom_left, bottom_right
    std::string scale = "fit";        // fit (keep aspect ratio), stretch, native
    bool loop = false;                // false: play once, then hide
    float dim_background = 0.0f;      // 0..1 black overlay behind the clip
    int fade_in_ms = 0;               // fade in time

    /** Returns nullopt when the response has no "play" member. */
    static std::optional<talk_media> from_json( const JsonObject &jo );
};

namespace dialogue_media
{
/** Start (or replace) the clip. Does nothing in non-tiles builds. */
void play( const talk_media &m );
/** Stop and free the clip. Safe to call at any time. */
void stop();
bool is_active();
/** Draw the current frame on top of the screen. Called from refresh_display() in sdltiles.cpp. */
void draw_overlay();
} // namespace dialogue_media
