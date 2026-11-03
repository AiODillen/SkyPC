#include "ui/game_brightness.hpp"
#include "ui/game_animation.hpp"
#include "OpenGLSupport.h"
#include "RmlUi_Renderer_GL3.h"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"%d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
struct TestSystem : Rml::SystemInterface {
    double now = 0;
    double GetElapsedTime() override { return now; }
};
int main() {
    if (!SDL_Init(SDL_INIT_VIDEO)) return 77;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    auto* window = SDL_CreateWindow("brightness test",96,96,SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    auto gl = window ? SDL_GL_CreateContext(window) : nullptr;
    if (!gl || !gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))) { SDL_Quit(); return 77; }
    {
        RenderInterface_GL3 renderer;
        TestSystem system;
        Rml::SetSystemInterface(&system);
        Rml::SetRenderInterface(&renderer);
        CHECK(Rml::Initialise());
        auto* context = Rml::CreateContext("test",{96,96}); CHECK(context);
        auto* doc = context->LoadDocumentFromMemory(R"(<rml><head><style>
            body { margin:0px; width:96px; height:96px; }
            div { display:block; }
            #native { position:absolute; left:8px; top:8px; width:64px; height:64px; }
            #solid { position:absolute; left:0px; top:0px; width:64px; height:24px; background-color:rgb(96,160,224); }
            #semi { position:absolute; left:0px; top:24px; width:64px; height:24px; background-color:rgba(96,160,224,50%); }
            #app { position:absolute; left:80px; top:8px; width:16px; height:24px; background-color:rgb(230,45,90); }
            </style></head><body><div id="native"><div id="solid"/><div id="semi"/></div><div id="app"/></body></rml>)");
        CHECK(doc); doc->Show(); auto* native = doc->GetElementById("native"); CHECK(native);
        const std::array<float,3> world{20,80,140}, colour{96,160,224};
        auto pixel = [](int x,int y) { std::array<unsigned char,4> p{}; glReadPixels(x,95-y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p.data()); return p; };
        for (bool hud_parent : {false,true}) {
          native->SetProperty("width",hud_parent ? "88px" : "64px");
          native->SetProperty("height",hud_parent ? "88px" : "64px");
          for (float white_level : {1.0f,252.0f/255.0f}) {
           for (uint16_t reg : {0,0x8008,0x8010,0x4008,0x4010,0x401f,0xc01f,0}) {
            const auto brightness = ui::GameBrightness::from_register(reg,white_level);
            ui::apply_game_brightness(native,brightness);
            const float f = brightness.amount, target = brightness.white ? white_level*255.0f : 0.0f;
            std::array<float,3> bg{};
            for (int c=0;c<3;++c) bg[c] = world[c]*(1-f)+target*f;
            glBindFramebuffer(GL_FRAMEBUFFER,0); glViewport(0,0,96,96);
            glClearColor(bg[0]/255,bg[1]/255,bg[2]/255,1); glClear(GL_COLOR_BUFFER_BIT);
            context->Update(); renderer.SetViewport(96,96); renderer.BeginFrame(); context->Render(); renderer.EndFrame();
            const auto opaque = pixel(16,16), semi = pixel(16,40), outside = pixel(76,76), app = pixel(88,16);
            std::fprintf(stderr,"reg=%04x solid=%u,%u,%u semi=%u,%u,%u outside=%u,%u,%u app=%u,%u,%u\n",reg,
                opaque[0],opaque[1],opaque[2],semi[0],semi[1],semi[2],outside[0],outside[1],outside[2],app[0],app[1],app[2]);
            for (int c=0;c<3;++c) {
                const float transformed = colour[c]*(1-f)+target*f;
                CHECK(std::abs(opaque[c]-transformed) <= 2);
                CHECK(std::abs(semi[c]-(0.5f*transformed+0.5f*bg[c])) <= 2);
                CHECK(std::abs(outside[c]-bg[c]) <= 1);
            }
            CHECK(app[0]==230 && app[1]==45 && app[2]==90); // application documents do not fade with the game
            CHECK(glGetError()==GL_NO_ERROR);
           }
          }
        }
        doc->Close(); context->Update();
        auto* animated = context->LoadDocumentFromMemory(R"(<rml><head><style>
            body {margin:0px; width:96px; height:96px;}
            div {display:block; position:absolute; top:8px; width:8px; height:8px; background-color:white;}
            </style></head><body><div class="dlg-more" style="left:8px"/><div class="kb-sel" style="left:24px"/>
            <div class="kb-ibeam" style="left:40px"/><div id="native-dlg-next" style="left:56px"/></body></rml>)");
        CHECK(animated); animated->Show();
        auto draw_animation = [&](uint64_t frame, double clock) {
            system.now = clock; ui::apply_game_animations(animated,frame);
            glBindFramebuffer(GL_FRAMEBUFFER,0); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
            context->Update(); renderer.BeginFrame(); context->Render(); renderer.EndFrame();
            std::array<unsigned char,96*96*4> pixels{};
            glReadPixels(0,0,96,96,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data()); return pixels;
        };
        const auto first = draw_animation(10,1.0);
        CHECK(first == draw_animation(10,42.75)); // paused guest / different host pace
        CHECK(first != draw_animation(26,43.0)); // guest phase still animates
        CHECK(first == draw_animation(10,100.0)); // replay at the same guest frame
        draw_animation(45,101.0); CHECK(pixel(44,12)[0]==0); // name-entry caret reaches its hidden phase
        animated->Close(); Rml::RemoveContext("test"); Rml::Shutdown();
    }
    SDL_GL_DestroyContext(gl); SDL_DestroyWindow(window); SDL_Quit();
    std::puts("PASS: native opaque/translucent RGB black/white fades, renderer white endpoints, clamp, recovery and application isolation");
}
