// VLM plays Super Mario Bros: the headless NES renders the screen, a vision-
// language model (served by llama.cpp's llama-server, OpenAI-compatible /v1/chat/
// completions with an image) looks at the frame and picks the next action, we
// apply it for a few frames, and repeat. NO training -- a general model reasons
// from pixels. Turn-based (the emulator waits while the VLM thinks), so CPU-slow
// inference is fine; play is crude but "sees and decides".
//
// Prereq: a running llama-server with a VLM + mmproj, e.g.
//   llama-server -m SmolVLM2-2.2B-Instruct-Q4_K_M.gguf \
//       --mmproj mmproj-SmolVLM2-2.2B-Instruct-Q8_0.gguf --port 8080 -c 4096
// Then: vlm_mario "Super Mario Bros (JU) (PRG 0).nes" [host] [port] [turns] [hold]
#include "nes.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"
#include "third_party/httplib.h"
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>

// ---- SMB RAM (same addresses as the DQN project) --------------------------
static int R(uint16_t a){ return nes::ram(a); }
static int level_x(){ return R(0x006D)*256 + R(0x0086); }
static int player_state(){ return R(0x000E); }
static int float_state(){ return R(0x001D); }
static int lives(){ return R(0x075A); }
static int vert_page(){ return R(0x00B5); }

// ---- action set the VLM chooses from --------------------------------------
struct Action { const char* name; uint8_t btn; const char* desc; };
static const Action ACTIONS[] = {
    {"RIGHT",     (uint8_t)(nes::RIGHT | nes::B),          "run right"},
    {"RIGHTJUMP", (uint8_t)(nes::RIGHT | nes::A | nes::B), "run right and jump (clear gaps/enemies/pipes)"},
    {"JUMP",      (uint8_t)(nes::A),                        "jump in place"},
    {"LEFT",      (uint8_t)(nes::LEFT),                     "step left"},
    {"WAIT",      (uint8_t)0,                               "do nothing (let an enemy pass)"},
};
static const int NACT = sizeof(ACTIONS)/sizeof(ACTIONS[0]);

// ---- base64 ---------------------------------------------------------------
static std::string b64(const unsigned char* d, size_t n){
    static const char* T="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; o.reserve((n+2)/3*4);
    for(size_t i=0;i<n;i+=3){
        int v=d[i]<<16; int rem=1;
        if(i+1<n){ v|=d[i+1]<<8; rem=2; }
        if(i+2<n){ v|=d[i+2]; rem=3; }
        o+=T[(v>>18)&63]; o+=T[(v>>12)&63];
        o+= rem>1 ? T[(v>>6)&63] : '=';
        o+= rem>2 ? T[v&63] : '=';
    }
    return o;
}

// PNG-encode the current NES framebuffer and base64 it.
static std::string frame_b64(){
    const uint32_t* px = nes::pixels();
    std::vector<unsigned char> rgb((size_t)nes::WIDTH*nes::HEIGHT*3);
    for(int i=0;i<nes::WIDTH*nes::HEIGHT;i++){ uint32_t p=px[i]; rgb[i*3]=(p>>16)&0xFF; rgb[i*3+1]=(p>>8)&0xFF; rgb[i*3+2]=p&0xFF; }
    int len=0;
    unsigned char* png = stbi_write_png_to_mem(rgb.data(), nes::WIDTH*3, nes::WIDTH, nes::HEIGHT, 3, &len);
    std::string out = png ? b64(png, len) : std::string();
    if(png) STBIW_FREE(png);
    return out;
}

static std::string json_escape(const std::string& s){
    std::string o; for(char c: s){ if(c=='"'||c=='\\') { o+='\\'; o+=c; } else if(c=='\n'){o+="\\n";} else o+=c; } return o;
}

// Extract choices[0].message.content from the server JSON (minimal parser).
static std::string extract_content(const std::string& body){
    size_t m = body.find("\"content\"");
    if(m==std::string::npos) return "";
    size_t q = body.find('"', m+9);            // opening quote of the value
    if(q==std::string::npos) return "";
    std::string out; bool esc=false;
    for(size_t i=q+1;i<body.size();++i){ char c=body[i];
        if(esc){ if(c=='n')out+='\n'; else out+=c; esc=false; }
        else if(c=='\\') esc=true;
        else if(c=='"') break;
        else out+=c;
    }
    return out;
}

// Pick the action whose name appears (first) in the VLM reply; default RIGHT.
static int parse_action(const std::string& reply){
    std::string up; for(char c: reply) up += (char)toupper((unsigned char)c);
    int best=-1; size_t bestpos=std::string::npos;
    for(int a=0;a<NACT;a++){ size_t p=up.find(ACTIONS[a].name); if(p!=std::string::npos && p<bestpos){ bestpos=p; best=a; } }
    return best<0 ? 0 : best;
}

int main(int argc, char** argv){
    const char* rom  = argc>1 ? argv[1] : "Super Mario Bros (JU) (PRG 0).nes";
    const char* host = argc>2 ? argv[2] : "localhost";
    int port         = argc>3 ? atoi(argv[3]) : 8080;
    int max_turns    = argc>4 ? atoi(argv[4]) : 200;
    int hold         = argc>5 ? atoi(argv[5]) : 14;   // frames to hold each action
    const char* out_mrun = argc>6 ? argv[6] : "web/run_vlm.bin";

    if(!nes::load_file(rom)){ std::printf("cannot load ROM: %s\n", rom); return 1; }
    // boot title -> 1-1
    auto runf=[&](int n,uint8_t b){ nes::set_buttons(0,b); for(int i=0;i<n;i++) nes::step_frame(); };
    runf(40,0); runf(8,nes::START); runf(4,0);
    nes::set_buttons(0,0);
    for(int i=0;i<300;i++){ nes::step_frame(); if(player_state()==0x08 && level_x()>0) break; }

    httplib::Client cli(host, port);
    cli.set_read_timeout(180, 0); cli.set_write_timeout(30, 0); cli.set_connection_timeout(10,0);

    const std::string sys =
        "You are an expert playing Super Mario Bros (NES). You see the game screen. "
        "Mario is the small red/brown character. Goal: reach the flagpole on the far RIGHT, "
        "avoid enemies (Goombas/Koopas) and don't fall into gaps. "
        "Reply with EXACTLY ONE action word: RIGHT, RIGHTJUMP, JUMP, LEFT, or WAIT. "
        "Use RIGHTJUMP to clear pipes, gaps, or enemies. No explanation.";

    // MRUN recording (RGB frames, like the DQN project's web viewer format).
    FILE* mf = std::fopen(out_mrun, "wb");
    uint32_t W=nes::WIDTH, H=nes::HEIGHT, nframes=0;
    if(mf){ std::fwrite("MRUN",1,4,mf); std::fwrite(&nframes,4,1,mf); std::fwrite(&W,4,1,mf); std::fwrite(&H,4,1,mf); }
    std::vector<unsigned char> rgb((size_t)W*H*3);
    auto grab=[&](){ if(!mf) return; const uint32_t* px=nes::pixels();
        for(uint32_t i=0;i<W*H;i++){ uint32_t p=px[i]; rgb[i*3]=(p>>16)&0xFF; rgb[i*3+1]=(p>>8)&0xFF; rgb[i*3+2]=p&0xFF; }
        std::fwrite(rgb.data(),1,rgb.size(),mf); ++nframes; };

    int maxx=0;
    for(int turn=0; turn<max_turns; ++turn){
        std::string img = frame_b64();
        std::string body =
            "{\"model\":\"vlm\",\"temperature\":0.1,\"max_tokens\":16,\"messages\":["
            "{\"role\":\"system\",\"content\":\"" + json_escape(sys) + "\"},"
            "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"Mario is at this screen. Which single action next?\"},"
            "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/png;base64," + img + "\"}}]}]}";

        auto res = cli.Post("/v1/chat/completions", body, "application/json");
        if(!res || res->status!=200){ std::printf("turn %d: HTTP error (%s)\n", turn, res?std::to_string(res->status).c_str():"no response"); break; }
        std::string reply = extract_content(res->body);
        int a = parse_action(reply);

        // apply the action for `hold` frames, recording each
        nes::set_buttons(0, ACTIONS[a].btn);
        bool dead=false, win=false;
        for(int f=0; f<hold; ++f){
            nes::step_frame(); grab();
            int st=player_state();
            if(st==0x06||st==0x0B||vert_page()>1) dead=true;
            if(float_state()==0x03) win=true;
            if(dead||win) break;
        }
        int x=level_x(); maxx=std::max(maxx,x);
        std::string r1 = reply.substr(0, reply.find('\n')); if(r1.size()>40) r1=r1.substr(0,40);
        std::printf("turn %3d  x=%4d  act=%-9s  vlm=\"%s\"\n", turn, x, ACTIONS[a].name, r1.c_str());
        std::fflush(stdout);
        if(win){ std::printf(">>> FLAG! x=%d\n", x); break; }
        if(dead){ std::printf(">>> died at x=%d\n", x); break; }
    }
    if(mf){ std::fseek(mf,4,SEEK_SET); std::fwrite(&nframes,4,1,mf); std::fclose(mf); }
    std::printf("done: max_x=%d, %u frames -> %s\n", maxx, nframes, out_mrun);
    return 0;
}
