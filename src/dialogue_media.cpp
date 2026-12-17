#include "dialogue_media.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

#include "debug.h"
#include "filesystem.h"
#include "json.h"

#if defined(TILES)
#include "sdl_utils.h"
#include "sdl/sdl_wrappers.h"
#include "sdltiles.h"
#endif

static void check_choice( const JsonObject &jo, const std::string &member, const std::string &value,
                          const std::vector<std::string> &allowed )
{
    if( std::ranges::find( allowed, value ) == allowed.end() ) {
        jo.throw_error( "invalid value \"" + value + "\"", member );
    }
}

static point read_point( const JsonObject &jo, const std::string &member, point fallback,
                         bool must_be_positive )
{
    if( jo.has_string( member ) ) {
        // "480x360"
        const std::string s = jo.get_string( member );
        int w = 0;
        int h = 0;
        if( std::sscanf( s.c_str(), "%dx%d", &w, &h ) != 2 ) {
            jo.throw_error( "expected \"WIDTHxHEIGHT\" or [ width, height ]", member );
        }
        fallback = point( w, h );
    } else if( jo.has_array( member ) ) {
        JsonArray ja = jo.get_array( member );
        const int x = ja.next_int();
        const int y = ja.next_int();
        fallback = point( x, y );
    }
    if( must_be_positive && ( fallback.x <= 0 || fallback.y <= 0 ) ) {
        jo.throw_error( "width and height must be positive", member );
    }
    return fallback;
}

std::optional<talk_media> talk_media::from_json( const JsonObject &jo )
{
    if( !jo.has_string( "play" ) ) {
        return std::nullopt;
    }
    talk_media m;
    m.path = jo.get_string( "play" );
    debugmsg( "MEDIA PARSED: %s", m.path );
    m.size = read_point( jo, "size", m.size, true );
    m.offset = read_point( jo, "offset", m.offset, false );
    m.align = jo.get_string( "align", "center" );
    check_choice( jo, "align", m.align, { "center", "left", "right", "top", "bottom", "top_left", "top_right", "bottom_left", "bottom_right" } );
    m.scale = jo.get_string( "scale", "fit" );
    check_choice( jo, "scale", m.scale, { "fit", "stretch", "native" } );
    m.loop = jo.get_bool( "loop", false );
    m.dim_background = std::clamp( static_cast<float>( jo.get_float( "dim_background", 0.0 ) ), 0.0f,
                                   1.0f );
    m.fade_in_ms = std::max( 0, jo.get_int( "fade_in", 0 ) );
    return m;
}

#if defined(TILES)

namespace
{
struct media_state {
    bool active = false;
    talk_media cfg;
    std::vector<SDL_Texture *> frames;
    std::vector<int> delays;   // ms per frame
    int src_w = 0;
    int src_h = 0;
    size_t cur = 0;
    Uint64 started = 0;
    Uint64 frame_started = 0;
};

media_state st;

void release()
{
    for( SDL_Texture *t : st.frames ) {
        SDL_DestroyTexture( t );
    }
    st.frames.clear();
    st.delays.clear();
    st.active = false;
    st.cur = 0;
}
} // namespace

void dialogue_media::stop()
{
    release();
}

bool dialogue_media::is_active()
{
    return st.active;
}

void dialogue_media::play( const talk_media &m )
{
    release();

    if( !file_exist( m.path ) ) {
        debugmsg( "dialogue media file '%s' not found (path is relative to the game folder)", m.path );
        return;
    }
    SDL_Renderer *r = get_sdl_renderer().get();
    if( r == nullptr ) {
        return;
    }
    IMG_Animation *anim = IMG_LoadAnimation( m.path.c_str() );
    if( anim == nullptr || anim->count <= 0 ) {
        debugmsg( "could not decode dialogue media '%s': %s", m.path, SDL_GetError() );
        if( anim != nullptr ) {
            IMG_FreeAnimation( anim );
        }
        return;
    }

    for( int i = 0; i < anim->count; i++ ) {
        SDL_Texture *t = SDL_CreateTextureFromSurface( r, anim->frames[i] );
        if( t == nullptr ) {
            debugmsg( "could not create texture for '%s': %s", m.path, SDL_GetError() );
            release();
            IMG_FreeAnimation( anim );
            return;
        }
        SDL_SetTextureBlendMode( t, SDL_BLENDMODE_BLEND );
        SDL_SetTextureScaleMode( t, SDL_SCALEMODE_LINEAR );
        st.frames.push_back( t );
        st.delays.push_back( anim->delays != nullptr ? std::max( anim->delays[i], 10 ) : 100 );
    }
    st.src_w = anim->w;
    st.src_h = anim->h;
    // textures hold the pixels now, free the CPU copies
    IMG_FreeAnimation( anim );

    st.cfg = m;
    st.cur = 0;
    st.started = SDL_GetTicks();
    st.frame_started = st.started;
    st.active = true;
}

void dialogue_media::draw_overlay()
{
    if( !st.active || st.frames.empty() ) {
        return;
    }
    SDL_Renderer *r = get_sdl_renderer().get();
    if( r == nullptr ) {
        return;
    }

    // advance the animation
    const Uint64 now = SDL_GetTicks();
    if( now - st.frame_started >= static_cast<Uint64>( st.delays[st.cur] ) ) {
        st.frame_started = now;
        if( st.cur + 1 < st.frames.size() ) {
            st.cur++;
        } else if( st.cfg.loop ) {
            st.cur = 0;
        } else {
            release();
            return;
        }
    }

    // size of the area we draw into (logical size if the renderer uses logical presentation)
    int out_w = 0;
    int out_h = 0;
    SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_DISABLED;
    if( !SDL_GetRenderLogicalPresentation( r, &out_w, &out_h, &mode ) ||
        mode == SDL_LOGICAL_PRESENTATION_DISABLED ) {
        SDL_GetCurrentRenderOutputSize( r, &out_w, &out_h );
    }
    if( out_w <= 0 || out_h <= 0 ) {
        return;
    }

    // clip size
    const float box_w = static_cast<float>( st.cfg.size.x );
    const float box_h = static_cast<float>( st.cfg.size.y );
    float dw = 0.0f;
    float dh = 0.0f;
    if( st.cfg.scale == "native" ) {
        dw = static_cast<float>( st.src_w );
        dh = static_cast<float>( st.src_h );
    } else if( st.cfg.scale == "stretch" ) {
        dw = box_w;
        dh = box_h;
    } else { // fit
        const float s = std::min( box_w / st.src_w, box_h / st.src_h );
        dw = st.src_w * s;
        dh = st.src_h * s;
    }

    // alignment
    constexpr float margin = 8.0f;
    const std::string &a = st.cfg.align;
    float x = ( out_w - dw ) / 2.0f;
    float y = ( out_h - dh ) / 2.0f;
    if( a == "left" || a == "top_left" || a == "bottom_left" ) {
        x = margin;
    } else if( a == "right" || a == "top_right" || a == "bottom_right" ) {
        x = out_w - dw - margin;
    }
    if( a == "top" || a == "top_left" || a == "top_right" ) {
        y = margin;
    } else if( a == "bottom" || a == "bottom_left" || a == "bottom_right" ) {
        y = out_h - dh - margin;
    }
    SDL_FRect dst = { x + st.cfg.offset.x, y + st.cfg.offset.y, dw, dh };

    float fade = 1.0f;
    if( st.cfg.fade_in_ms > 0 ) {
        fade = std::clamp( static_cast<float>( now - st.started ) / st.cfg.fade_in_ms, 0.0f, 1.0f );
    }

    // remember renderer state so we do not disturb the game's own drawing
    Uint8 pr = 0;
    Uint8 pg = 0;
    Uint8 pb = 0;
    Uint8 pa = 0;
    SDL_BlendMode pmode = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawColor( r, &pr, &pg, &pb, &pa );
    SDL_GetRenderDrawBlendMode( r, &pmode );

    if( st.cfg.dim_background > 0.0f ) {
        SDL_SetRenderDrawBlendMode( r, SDL_BLENDMODE_BLEND );
        SDL_SetRenderDrawColor( r, 0, 0, 0, static_cast<Uint8>( 255.0f * st.cfg.dim_background * fade ) );
        SDL_RenderFillRect( r, nullptr ); // nullptr = whole target
    }
    SDL_Texture *t = st.frames[st.cur];
    SDL_SetTextureAlphaMod( t, static_cast<Uint8>( 255.0f * fade ) );
    SDL_RenderTexture( r, t, nullptr, &dst );

    SDL_SetRenderDrawBlendMode( r, pmode );
    SDL_SetRenderDrawColor( r, pr, pg, pb, pa );
}

#else // !TILES: curses cannot draw images

void dialogue_media::play( const talk_media & ) {}
void dialogue_media::stop() {}
bool dialogue_media::is_active()
{
    return false;
}
void dialogue_media::draw_overlay() {}

#endif
