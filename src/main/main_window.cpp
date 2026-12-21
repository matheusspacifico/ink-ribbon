// Windowed host: the recompiled game on the stock runtime with RT64 for
// video and SDL2 for the window, input and audio output.
//
//   ink-ribbon <rom.z64> [--seconds N] [--mem 4|8] [--verbose] [--trace-sched]
//
// Keyboard: arrows = D-pad, W A S D = stick, X = A, Z = B, Enter = Start,
// left Shift = Z trigger, Q / E = L / R, I J K L = C up/left/down/right.
// A game controller, if one is connected, is read as well.
#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#include <SDL2/SDL.h>
// Xlib macros that SDL can drag in and that collide with enumerators.
#undef None
#undef Status
#undef LockMask
#undef ControlMask
#undef Success
#undef Always

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"

#include "../pc/rt64_context.hpp"
#include "host.hpp"
#include "re2.hpp"

namespace {

// --- Window ----------------------------------------------------------------

SDL_Window* window = nullptr;

ultramodern::gfx_callbacks_t::gfx_data_t create_gfx() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        std::exit(1);
    }
    printf("[host] SDL video driver: %s\n", SDL_GetCurrentVideoDriver());
    return nullptr;
}

ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    // RT64 is built with RT64_SDL_WINDOW_VULKAN: it takes the SDL window
    // and creates its Vulkan surface through SDL.
    window = SDL_CreateWindow("ink-ribbon", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              960, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN);
    if (window == nullptr) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        std::exit(1);
    }
    return window;
}

// --- Input -----------------------------------------------------------------

// N64 controller button bits, as osContGetReadData reports them.
enum : uint16_t {
    BTN_A = 0x8000, BTN_B = 0x4000, BTN_Z = 0x2000, BTN_START = 0x1000,
    BTN_DUP = 0x0800, BTN_DDOWN = 0x0400, BTN_DLEFT = 0x0200, BTN_DRIGHT = 0x0100,
    BTN_L = 0x0020, BTN_R = 0x0010,
    BTN_CUP = 0x0008, BTN_CDOWN = 0x0004, BTN_CLEFT = 0x0002, BTN_CRIGHT = 0x0001,
};

struct KeyMap { SDL_Scancode key; uint16_t button; };
const KeyMap key_map[] = {
    { SDL_SCANCODE_X, BTN_A }, { SDL_SCANCODE_Z, BTN_B }, { SDL_SCANCODE_LSHIFT, BTN_Z },
    { SDL_SCANCODE_RETURN, BTN_START },
    { SDL_SCANCODE_UP, BTN_DUP }, { SDL_SCANCODE_DOWN, BTN_DDOWN },
    { SDL_SCANCODE_LEFT, BTN_DLEFT }, { SDL_SCANCODE_RIGHT, BTN_DRIGHT },
    { SDL_SCANCODE_Q, BTN_L }, { SDL_SCANCODE_E, BTN_R },
    { SDL_SCANCODE_I, BTN_CUP }, { SDL_SCANCODE_K, BTN_CDOWN },
    { SDL_SCANCODE_J, BTN_CLEFT }, { SDL_SCANCODE_L, BTN_CRIGHT },
};

struct PadMap { SDL_GameControllerButton pad; uint16_t button; };
const PadMap pad_map[] = {
    { SDL_CONTROLLER_BUTTON_A, BTN_A }, { SDL_CONTROLLER_BUTTON_X, BTN_B },
    { SDL_CONTROLLER_BUTTON_START, BTN_START },
    { SDL_CONTROLLER_BUTTON_DPAD_UP, BTN_DUP }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, BTN_DDOWN },
    { SDL_CONTROLLER_BUTTON_DPAD_LEFT, BTN_DLEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, BTN_DRIGHT },
    { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, BTN_L }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, BTN_R },
};

// Written by the main thread (which owns SDL's event queue), read by the
// game's controller thread.
std::atomic<uint16_t> input_buttons{ 0 };
std::atomic<float> input_x{ 0.0f };
std::atomic<float> input_y{ 0.0f };
SDL_GameController* controller = nullptr;

void sample_input() {
    uint16_t buttons = 0;
    float x = 0.0f, y = 0.0f;

    const Uint8* keys = SDL_GetKeyboardState(nullptr);
    for (const KeyMap& m : key_map) {
        if (keys[m.key]) {
            buttons |= m.button;
        }
    }
    x += (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f);
    y += (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f);

    if (controller != nullptr) {
        for (const PadMap& m : pad_map) {
            if (SDL_GameControllerGetButton(controller, m.pad)) {
                buttons |= m.button;
            }
        }
        auto axis = [](SDL_GameControllerAxis a) {
            float v = SDL_GameControllerGetAxis(controller, a) / 32767.0f;
            return (v > -0.15f && v < 0.15f) ? 0.0f : v;
        };
        x += axis(SDL_CONTROLLER_AXIS_LEFTX);
        y -= axis(SDL_CONTROLLER_AXIS_LEFTY);
        if (SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 8000) {
            buttons |= BTN_Z;
        }
        float cx = axis(SDL_CONTROLLER_AXIS_RIGHTX), cy = axis(SDL_CONTROLLER_AXIS_RIGHTY);
        if (cx > 0.5f) buttons |= BTN_CRIGHT;
        if (cx < -0.5f) buttons |= BTN_CLEFT;
        if (cy > 0.5f) buttons |= BTN_CDOWN;
        if (cy < -0.5f) buttons |= BTN_CUP;
    }

    input_buttons.store(buttons);
    input_x.store(x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x);
    input_y.store(y < -1.0f ? -1.0f : y > 1.0f ? 1.0f : y);
}

// Called about once per millisecond on the main thread by recomp::start.
void update_gfx(ultramodern::gfx_callbacks_t::gfx_data_t) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_QUIT:
            ultramodern::quit();
            break;
        case SDL_CONTROLLERDEVICEADDED:
            if (controller == nullptr) {
                controller = SDL_GameControllerOpen(event.cdevice.which);
                if (controller != nullptr) {
                    printf("[host] controller: %s\n", SDL_GameControllerName(controller));
                }
            }
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            if (controller != nullptr &&
                event.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller))) {
                SDL_GameControllerClose(controller);
                controller = nullptr;
            }
            break;
        default:
            break;
        }
    }
    sample_input();
}

void poll_input() {}
bool get_input(int controller_num, uint16_t* buttons, float* x, float* y) {
    if (controller_num != 0) {
        return false;
    }
    *buttons = input_buttons.load() | host::scripted_buttons();
    *x = input_x.load();
    *y = input_y.load();
    return true;
}
void set_rumble(int, bool) {}
ultramodern::input::connected_device_info_t get_connected_device_info(int controller_num) {
    if (controller_num == 0) {
        return { ultramodern::input::Device::Controller, ultramodern::input::Pak::None };
    }
    return { ultramodern::input::Device::None, ultramodern::input::Pak::None };
}

// --- Audio -----------------------------------------------------------------
//
// The game hands over buffers of interleaved 16-bit stereo at the rate it
// set with osAiSetFrequency. An SDL audio stream resamples them to the
// device's rate; the device pulls from SDL's queue.

constexpr int output_rate = 48000;
SDL_AudioDeviceID audio_device = 0;
SDL_AudioStream* audio_stream = nullptr;
uint32_t game_rate = 48000;
std::mutex audio_mutex;

// For the report at the end of a timed run: was anything but silence played?
std::atomic<uint64_t> audio_buffers{ 0 };
std::atomic<int> audio_peak{ 0 };
std::atomic<uint64_t> audio_dropped{ 0 };
std::atomic<uint64_t> audio_underruns{ 0 };

void audio_report() {
    printf("[audio] %" PRIu64 " buffers queued, %" PRIu64 " dropped, %" PRIu64
           " arrived with the device empty, peak sample %d of 32767, device %s\n",
           audio_buffers.load(), audio_dropped.load(), audio_underruns.load(), audio_peak.load(),
           audio_device != 0 ? "open" : "not open");
}

void set_frequency(uint32_t freq) {
    std::lock_guard lock{ audio_mutex };
    if (audio_stream != nullptr && freq == game_rate) {
        return;
    }
    if (audio_stream != nullptr) {
        SDL_FreeAudioStream(audio_stream);
    }
    game_rate = freq;
    re2::audio_set_rate(freq);
    audio_stream = SDL_NewAudioStream(AUDIO_S16SYS, 2, (int)freq, AUDIO_S16SYS, 2, output_rate);
    printf("[audio] game output frequency %" PRIu32 " Hz\n", freq);
    fflush(stdout);
}

void queue_samples(int16_t* samples, size_t sample_count) {
    static std::vector<int16_t> buffer;
    re2::audio_buffer_received(sample_count / 2);
    std::lock_guard lock{ audio_mutex };
    if (audio_device == 0 || audio_stream == nullptr) {
        return;
    }
    // More than a quarter of a second waiting means the game is producing
    // faster than the device plays; drop this buffer rather than let the
    // delay grow.
    Uint32 queued_bytes = SDL_GetQueuedAudioSize(audio_device);
    if (queued_bytes == 0 && audio_buffers.load() != 0) {
        // The device ran dry before this buffer arrived: an audible gap.
        ++audio_underruns;
        if (re2::verbose) {
            printf("[%6u ms] [audio] device empty\n", re2::now_ms());
        }
    }
    if (queued_bytes > output_rate * 4 / 4) {
        ++audio_dropped;
        return;
    }
    // RDRAM is kept as host-order 32-bit words, so the two 16-bit samples
    // of each frame arrive swapped.
    buffer.resize(sample_count);
    int peak = audio_peak.load();
    for (size_t i = 0; i + 1 < sample_count; i += 2) {
        buffer[i] = samples[i + 1];
        buffer[i + 1] = samples[i];
        peak = std::max({ peak, std::abs((int)samples[i]), std::abs((int)samples[i + 1]) });
    }
    audio_peak.store(peak);
    ++audio_buffers;
    SDL_AudioStreamPut(audio_stream, buffer.data(), (int)(sample_count * sizeof(int16_t)));
    int available = SDL_AudioStreamAvailable(audio_stream);
    if (available > 0) {
        buffer.resize((size_t)available / sizeof(int16_t));
        int got = SDL_AudioStreamGet(audio_stream, buffer.data(), available);
        if (got > 0) {
            SDL_QueueAudio(audio_device, buffer.data(), (Uint32)got);
        }
    }
}

// Frames (at the game's rate) that have been handed over and not yet played.
size_t get_frames_remaining() {
    if (audio_device == 0) {
        return 0;
    }
    uint64_t queued_frames = SDL_GetQueuedAudioSize(audio_device) / (2 * sizeof(int16_t));
    return (size_t)(queued_frames * game_rate / output_rate);
}

void open_audio() {
    SDL_AudioSpec want{};
    want.freq = output_rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    audio_device = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (audio_device == 0) {
        // Not fatal: the game runs the same with nowhere to play sound.
        fprintf(stderr, "[audio] no output device (%s); running silent\n", SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(audio_device, 0);
}

} // namespace

int main(int argc, char** argv) {
    host::Options options;
    if (!host::parse_args(argc, argv, options)) {
        return 2;
    }
    if (!host::register_game(options)) {
        return 1;
    }

    ultramodern::renderer::GraphicsConfig gfx{};
    gfx.developer_mode = false;
    gfx.res_option = ultramodern::renderer::Resolution::Auto;
    gfx.wm_option = ultramodern::renderer::WindowMode::Windowed;
    gfx.hr_option = ultramodern::renderer::HUDRatioMode::Original;
    gfx.api_option = ultramodern::renderer::GraphicsApi::Auto;
    gfx.ar_option = ultramodern::renderer::AspectRatio::Original;
    gfx.msaa_option = ultramodern::renderer::Antialiasing::None;
    gfx.rr_option = ultramodern::renderer::RefreshRate::Original;
    gfx.hpfb_option = ultramodern::renderer::HighPrecisionFramebuffer::Auto;
    gfx.rr_manual_value = 60;
    gfx.ds_option = 1;
    ultramodern::renderer::set_graphics_config(gfx);

    host::start_watchdog(options, audio_report);

    recomp::Configuration cfg = host::base_configuration();
    cfg.renderer_callbacks = { .create_render_context = pc::create_render_context };
    cfg.audio_callbacks = {
        .queue_samples = queue_samples,
        .get_frames_remaining = get_frames_remaining,
        .set_frequency = set_frequency,
    };
    cfg.input_callbacks = {
        .poll_input = poll_input,
        .get_input = get_input,
        .set_rumble = set_rumble,
        .get_connected_device_info = get_connected_device_info,
    };
    cfg.gfx_callbacks = { .create_gfx = create_gfx, .create_window = create_window, .update_gfx = update_gfx };

    // SDL has to be up before the audio device is opened; create_gfx runs
    // inside recomp::start, so open the device from the first update.
    static bool audio_opened = false;
    cfg.gfx_callbacks.update_gfx = [](ultramodern::gfx_callbacks_t::gfx_data_t data) {
        if (!audio_opened) {
            audio_opened = true;
            open_audio();
        }
        update_gfx(data);
    };

    re2::start_audio_pacer(get_frames_remaining);
    host::start_game_when_ready();
    recomp::start(cfg);
    return 0;
}
