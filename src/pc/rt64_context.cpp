// RT64 behind ultramodern's RendererContext. Follows Zelda64Recomp's
// src/main/rt64_render_context.cpp (same RT64 commit), without its UI hooks
// and texture packs, and with the one method this runtime version adds
// (send_dummy_workload).
#include <algorithm>
#include <cassert>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>

#define HLSL_CPU
#include "hle/rt64_application.h"

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"

#include "../main/host.hpp"
#include "re2.hpp"
#include "rt64_context.hpp"

namespace {

// RT64 wants pointers to the console's RSP memory and RDP registers. With
// display lists interpreted at a high level nothing meaningful is in them.
uint8_t rsp_dmem[0x1000];
uint8_t rsp_imem[0x1000];
unsigned char rom_header[0x40];
uint32_t mi_intr_reg;
uint32_t dpc_start_reg, dpc_end_reg, dpc_current_reg, dpc_status_reg;
uint32_t dpc_clock_reg, dpc_bufbusy_reg, dpc_pipebusy_reg, dpc_tmem_reg;

void check_interrupts() {}

namespace um = ultramodern::renderer;
using RT64Config = RT64::UserConfiguration;

void apply_config(RT64::Application* app, const um::GraphicsConfig& config) {
    switch (config.res_option) {
    default:
    case um::Resolution::Auto:
        app->userConfig.resolution = RT64Config::Resolution::WindowIntegerScale;
        app->userConfig.downsampleMultiplier = 1;
        break;
    case um::Resolution::Original:
        app->userConfig.resolution = RT64Config::Resolution::Manual;
        app->userConfig.resolutionMultiplier = std::max(config.ds_option, 1);
        app->userConfig.downsampleMultiplier = std::max(config.ds_option, 1);
        break;
    case um::Resolution::Original2x:
        app->userConfig.resolution = RT64Config::Resolution::Manual;
        app->userConfig.resolutionMultiplier = 2.0 * std::max(config.ds_option, 1);
        app->userConfig.downsampleMultiplier = std::max(config.ds_option, 1);
        break;
    }
    // Everything this game draws is 4:3; widescreen is not attempted.
    app->userConfig.aspectRatio = RT64Config::AspectRatio::Original;
    app->userConfig.extAspectRatio = RT64Config::AspectRatio::Original;
    switch (config.msaa_option) {
    default:
    case um::Antialiasing::None: app->userConfig.antialiasing = RT64Config::Antialiasing::None; break;
    case um::Antialiasing::MSAA2X: app->userConfig.antialiasing = RT64Config::Antialiasing::MSAA2X; break;
    case um::Antialiasing::MSAA4X: app->userConfig.antialiasing = RT64Config::Antialiasing::MSAA4X; break;
    case um::Antialiasing::MSAA8X: app->userConfig.antialiasing = RT64Config::Antialiasing::MSAA8X; break;
    }
    app->userConfig.refreshRate = RT64Config::RefreshRate::Original;
    app->userConfig.internalColorFormat = RT64Config::InternalColorFormat::Automatic;
    app->userConfig.displayBuffering = RT64Config::DisplayBuffering::Triple;
}

um::SetupResult map_setup_result(RT64::Application::SetupResult result) {
    switch (result) {
    case RT64::Application::SetupResult::Success: return um::SetupResult::Success;
    case RT64::Application::SetupResult::DynamicLibrariesNotFound: return um::SetupResult::DynamicLibrariesNotFound;
    case RT64::Application::SetupResult::InvalidGraphicsAPI: return um::SetupResult::InvalidGraphicsAPI;
    case RT64::Application::SetupResult::GraphicsAPINotFound: return um::SetupResult::GraphicsAPINotFound;
    case RT64::Application::SetupResult::GraphicsDeviceNotFound: return um::SetupResult::GraphicsDeviceNotFound;
    }
    return um::SetupResult::GraphicsDeviceNotFound;
}

const char* setup_result_name(um::SetupResult result) {
    switch (result) {
    case um::SetupResult::Success: return "success";
    case um::SetupResult::DynamicLibrariesNotFound: return "dynamic libraries not found";
    case um::SetupResult::InvalidGraphicsAPI: return "invalid graphics API";
    case um::SetupResult::GraphicsAPINotFound: return "graphics API not found";
    case um::SetupResult::GraphicsDeviceNotFound: return "no graphics device found";
    }
    return "?";
}

class RT64Context final : public um::RendererContext {
public:
    RT64Context(uint8_t* rdram, um::WindowHandle window, bool developer_mode) {
        RT64::Application::Core core{};
        core.window = window;
        core.checkInterrupts = check_interrupts;
        core.HEADER = rom_header;
        core.RDRAM = rdram;
        core.DMEM = rsp_dmem;
        core.IMEM = rsp_imem;
        core.MI_INTR_REG = &mi_intr_reg;
        core.DPC_START_REG = &dpc_start_reg;
        core.DPC_END_REG = &dpc_end_reg;
        core.DPC_CURRENT_REG = &dpc_current_reg;
        core.DPC_STATUS_REG = &dpc_status_reg;
        core.DPC_CLOCK_REG = &dpc_clock_reg;
        core.DPC_BUFBUSY_REG = &dpc_bufbusy_reg;
        core.DPC_PIPEBUSY_REG = &dpc_pipebusy_reg;
        core.DPC_TMEM_REG = &dpc_tmem_reg;

        um::ViRegs* vi = um::get_vi_regs();
        core.VI_STATUS_REG = &vi->VI_STATUS_REG;
        core.VI_ORIGIN_REG = &vi->VI_ORIGIN_REG;
        core.VI_WIDTH_REG = &vi->VI_WIDTH_REG;
        core.VI_INTR_REG = &vi->VI_INTR_REG;
        core.VI_V_CURRENT_LINE_REG = &vi->VI_V_CURRENT_LINE_REG;
        core.VI_TIMING_REG = &vi->VI_TIMING_REG;
        core.VI_V_SYNC_REG = &vi->VI_V_SYNC_REG;
        core.VI_H_SYNC_REG = &vi->VI_H_SYNC_REG;
        core.VI_LEAP_REG = &vi->VI_LEAP_REG;
        core.VI_H_START_REG = &vi->VI_H_START_REG;
        core.VI_V_START_REG = &vi->VI_V_START_REG;
        core.VI_V_BURST_REG = &vi->VI_V_BURST_REG;
        core.VI_X_SCALE_REG = &vi->VI_X_SCALE_REG;
        core.VI_Y_SCALE_REG = &vi->VI_Y_SCALE_REG;

        RT64::ApplicationConfiguration app_config;
        app_config.useConfigurationFile = false;
        app = std::make_unique<RT64::Application>(core, app_config);

        apply_config(app.get(), um::get_graphics_config());
        app->userConfig.developerMode = developer_mode;
        app->userConfig.graphicsAPI = RT64Config::GraphicsAPI::Automatic;

        setup_result = map_setup_result(app->setup(0));
        chosen_api = um::GraphicsApi::Vulkan;
        if (setup_result != um::SetupResult::Success) {
            fprintf(stderr, "[gfx] RT64 setup failed: %s\n", setup_result_name(setup_result));
            app = nullptr;
            return;
        }
        printf("[gfx] RT64 is using the device \"%s\"\n",
               app->device->getDescription().name.c_str());
        fflush(stdout);
    }

    bool valid() override { return static_cast<bool>(app); }

    bool update_config(const um::GraphicsConfig& old_config, const um::GraphicsConfig& new_config) override {
        if (old_config == new_config) {
            return false;
        }
        apply_config(app.get(), new_config);
        app->updateUserConfig(true);
        if (new_config.msaa_option != old_config.msaa_option) {
            app->updateMultisampling();
        }
        return true;
    }

    void enable_instant_present() override {
        app->enhancementConfig.presentation.mode =
            RT64::EnhancementConfiguration::Presentation::Mode::PresentEarly;
        app->updateEnhancementConfig();
    }

    void send_dl(const OSTask* task) override {
        static uint64_t n = 0;
        host::count_display_list();
        if (++n <= 3 || re2::verbose) {
            printf("[gfx] display list %" PRIu64 ": microcode 0x%08" PRIX32 ", data 0x%08" PRIX32 "\n",
                   n, (uint32_t)task->t.ucode, (uint32_t)task->t.data_ptr);
            fflush(stdout);
        }
        app->state->rsp->reset();
        app->interpreter->loadUCodeGBI(task->t.ucode & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF, true);
        app->processDisplayLists(app->core.RDRAM, task->t.data_ptr & 0x3FFFFFF, 0, true);
    }

    // The runtime asks for this only before the game has started, to keep a
    // launcher menu drawn. There is no launcher here.
    void send_dummy_workload(uint32_t) override {}

    void update_screen() override {
        host::count_screen_update();
        app->updateScreen();
    }

    void shutdown() override {
        if (app != nullptr) {
            app->end();
        }
    }

    uint32_t get_display_framerate() const override {
        return app->presentQueue->ext.sharedResources->swapChainRate;
    }

    float get_resolution_scale() const override {
        constexpr int reference_height = 240;
        switch (app->userConfig.resolution) {
        case RT64Config::Resolution::WindowIntegerScale:
            if (app->sharedQueueResources->swapChainHeight > 0) {
                return std::max(float((app->sharedQueueResources->swapChainHeight + reference_height - 1) / reference_height), 1.0f);
            }
            return 1.0f;
        case RT64Config::Resolution::Manual:
            return float(app->userConfig.resolutionMultiplier);
        default:
            return 1.0f;
        }
    }

private:
    std::unique_ptr<RT64::Application> app;
};

} // namespace

std::unique_ptr<um::RendererContext> pc::create_render_context(
        uint8_t* rdram, um::WindowHandle window, bool developer_mode) {
    return std::make_unique<RT64Context>(rdram, window, developer_mode);
}
