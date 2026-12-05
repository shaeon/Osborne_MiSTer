// Osborne 1 - Verilator testbench
// Shaeon (Carlos Palmero); scripting, PNG and pass/fail additions 2026-12.
//
// Usage: ./obj/vsim [options]
//   -a img / -b img      disk images for drives A: and B: (written back to img.out)
//   -t secs              emulated seconds to run (default 6)
//   -k t "keys"          at time t (or as soon as the previous step is done), type keys
//   -w "text" "keys"     wait until the screen contains text, then type keys
//   -on "text" "keys"    one-shot trigger: whenever the screen first contains text, type keys
//   -shot t name         save a PNG of the screen at time t (name.png in the output dir)
//   -until "text"        stop once all steps are done and the screen contains text and has
//                        not changed for -settle secs (default 0.5)
//   -wsettle secs        -w steps also need the screen to have been still for secs (default 0)
//   -idle secs           stop when no keys are pending and the screen has not changed for secs
//   -stopon "text"       stop as soon as the screen contains text (e.g. an error message)
//   -expect "text"       pass/fail: the final screen must contain text (repeatable)
//   -o dir               output directory for screen.txt, frame.png, frame.pgm, ram.bin
//   -p                   SCREEN-PAC installed
//   -roms dir            folder with boot0.rom (BIOS) and boot1.rom (characters), as in
//                        osborne.zip (default $OSB_ROMS, else sim/roms)
//   -s t "text"          serial input at time t
//   -save f / -load f    Verilator state
//   -v n                 I/O trace;  -f t0 t1  write fetch addresses to fetch.txt
//
// Steps (-k and -w) run in command-line order, each after the previous one has been typed.
// Keys: plain ASCII (shift is added for capitals and symbols), a real newline or the two
//   characters \n = RETURN (also \e = ESC, \t = TAB, \\ = backslash), and tokens
//   {ESC} {RET} {TAB} {BS} {UP} {DOWN} {LEFT} {RIGHT} {SP} {F10} {LOCK} {^X} (ctrl+letter)
//   {P n} (pause n tenths of a second)  {{ = a literal '{'
// Exit status: 0 pass, 1 an -expect text is missing, 2 a -w step never matched, 3 usage error.

#include "Vosborne1.h"
#include "Vosborne1___024root.h"
#include "verilated.h"
#include "verilated_save.h"
#include <zlib.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include <sys/stat.h>

static const double CLK = 31948800.0;
static Vosborne1 *top;
static uint64_t clk_cnt = 0;
static std::vector<uint8_t> img[2];
static std::string imgname[2];
static std::string outdir = ".";
static std::string P(const std::string &n) { return outdir + "/" + n; }

// ---------------------------------------------------------------- framebuffer
static uint8_t fb[260][1024];
static int fx=0, fy=0, frames=0;
static int old_hs=0, old_vs=0;
static bool new_frame=false;

static void save_pgm(const std::string &fn) {
    FILE *f=fopen(fn.c_str(),"wb"); if(!f) return;
    fprintf(f,"P5\n1024 260\n255\n"); fwrite(fb,1,sizeof(fb),f); fclose(f);
}

static void png_chunk(FILE *f, const char *type, const uint8_t *d, uint32_t n) {
    uint8_t b[4]={uint8_t(n>>24),uint8_t(n>>16),uint8_t(n>>8),uint8_t(n)}; fwrite(b,1,4,f);
    uLong c=crc32(0,(const Bytef*)type,4); if(n) c=crc32(c,d,n);
    fwrite(type,1,4,f); if(n) fwrite(d,1,n,f);
    uint8_t cb[4]={uint8_t(c>>24),uint8_t(c>>16),uint8_t(c>>8),uint8_t(c)}; fwrite(cb,1,4,f);
}
// 1024x520 RGB (each line doubled), green phosphor
static void save_png(const std::string &fn) {
    const int W=1024, H=520;
    std::vector<uint8_t> raw((size_t)H*(W*3+1));
    for (int y=0;y<H;y++) {
        uint8_t *p=&raw[(size_t)y*(W*3+1)]; *p++=0;
        for (int x=0;x<W;x++) { int v=fb[y/2][x]; *p++=v*0x33/255; *p++=v; *p++=v*0x33/255; }
    }
    uLongf zn=compressBound(raw.size()); std::vector<uint8_t> z(zn);
    compress2(z.data(),&zn,raw.data(),raw.size(),6);
    FILE *f=fopen(fn.c_str(),"wb"); if(!f) return;
    static const uint8_t sig[8]={0x89,'P','N','G','\r','\n',0x1a,'\n'}; fwrite(sig,1,8,f);
    uint8_t ih[13]={0,0,W>>8,W&255, 0,0,H>>8,H&255, 8,2,0,0,0};
    png_chunk(f,"IHDR",ih,13); png_chunk(f,"IDAT",z.data(),zn); png_chunk(f,"IEND",nullptr,0);
    fclose(f);
}

static void tick() {
    // clk_vid = 2 x clk_sys, rising edges aligned
    auto cap=[&](){
        if (top->ce_pix) {
            if (top->hsync && !old_hs) { fx=0; fy++; }
            if (top->vsync && !old_vs) { fy=0; frames++; new_frame=true; }
            old_hs=top->hsync; old_vs=top->vsync;
            if (fx<1024 && fy<260) fb[fy][fx]=top->video;
            fx++;
        }
    };
    top->clk_sys = 1; top->clk_vid = 1; top->eval(); cap();
    top->clk_vid = 0; top->eval();
    top->clk_vid = 1; top->eval(); cap();
    top->clk_sys = 0; top->clk_vid = 0; top->eval();
    clk_cnt++;
}

// ---------------------------------------------------------------- SD / trace
static int sd_state[2]={0,0}; static int sd_cnt[2]; static int sd_wrmode[2]; static uint32_t sd_lbav[2];

static int trace=0; static int rd_pend=0; static int rd_addr=0;
static void do_trace() {
    if(!trace) return;
    auto r=top->rootp;
    if (r->osborne1__DOT__cs_fdc && r->osborne1__DOT__mem_wr_stb)
        printf("%.6f FDC W %d <= %02X  pa=%02X pb=%02X\n", clk_cnt/CLK, r->osborne1__DOT__addr&3, r->osborne1__DOT__cpu_dout, r->osborne1__DOT__vpia_pa, r->osborne1__DOT__vpia_pb);
    { static int na=0; static int ordrf=0; int rd=r->osborne1__DOT__acia__DOT__rdrf; if(rd!=ordrf){ordrf=rd; printf("%.6f ACIA RDRF=%d\n", clk_cnt/CLK, rd);}
      if (r->osborne1__DOT__cs_acia && (r->osborne1__DOT__mem_wr_stb) && na++<200) printf("%.6f ACIA W %d <= %02X\n", clk_cnt/CLK, r->osborne1__DOT__addr&1, r->osborne1__DOT__cpu_dout); }
    { static int ns=0; if (r->osborne1__DOT__cs_spac && r->osborne1__DOT__mem_wr_stb && ns++<50) printf("%.6f SPAC W <= %02X\n", clk_cnt/CLK, r->osborne1__DOT__cpu_dout); }
    static int lastdin=0; static int oldrom=-1; static int nio=0, nint=0;
    if (r->osborne1__DOT__io_wr_stb && (r->osborne1__DOT__addr&2)==0 && nio++<40) printf("%.6f IO W %04X <= %02X\n", clk_cnt/CLK, r->osborne1__DOT__addr, r->osborne1__DOT__cpu_dout);
    if (r->osborne1__DOT__inta_stb && nint++<10) printf("%.6f INTA rom=%d ub4a=%d\n", clk_cnt/CLK, r->osborne1__DOT__rom_mode, r->osborne1__DOT__ub4a);
    if (r->osborne1__DOT__rom_mode != oldrom) { oldrom=r->osborne1__DOT__rom_mode; static int nr=0; if(nr++<40) printf("%.6f ROMMODE=%d A=%04X\n", clk_cnt/CLK, oldrom, r->osborne1__DOT__addr); }
    if (r->osborne1__DOT__cs_fdc && r->osborne1__DOT__mem_rd_stb) { rd_pend=1; rd_addr=r->osborne1__DOT__addr&3; }
    if (rd_pend && r->osborne1__DOT__mem_rd) lastdin=r->osborne1__DOT__cpu_din;
    if (rd_pend && !r->osborne1__DOT__mem_rd) { rd_pend=0; if(trace>1 || rd_addr!=3) printf("%.6f FDC R %d => %02X\n", clk_cnt/CLK, rd_addr, lastdin); }
}
static double ftrace_from=1e9, ftrace_to=0; static FILE *ff=nullptr;
static void sd_service() {
    do_trace();
    { double t=clk_cnt/CLK; if (t>=ftrace_from && t<ftrace_to && top->rootp->osborne1__DOT__fetch_stb) { if(!ff) ff=fopen("fetch.txt","w"); fprintf(ff,"%04X %d\n", top->rootp->osborne1__DOT__addr, top->rootp->osborne1__DOT__rom_mode);} }
    for (int d=0; d<2; d++) {
        switch (sd_state[d]) {
        case 0:
            if ((top->sd_rd>>d)&1 || (top->sd_wr>>d)&1) {
                sd_wrmode[d]=(top->sd_wr>>d)&1; sd_lbav[d]=top->sd_lba[d];
                top->sd_ack |= (1<<d); sd_state[d]=1; sd_cnt[d]=0;
            }
            break;
        case 1: { // transfer 512 bytes, one byte per 4 clocks
            int i=sd_cnt[d];
            if (!sd_wrmode[d]) {
                if ((i&3)==0 && i/4<512) {
                    size_t o=(size_t)sd_lbav[d]*512+i/4;
                    top->sd_buff_addr=i/4; top->sd_buff_dout = o<img[d].size()?img[d][o]:0xE5; top->sd_buff_wr=1;
                } else top->sd_buff_wr=0;
            } else {
                if ((i&3)==0 && i/4<512) top->sd_buff_addr=i/4;
                if ((i&3)==3 && i/4<512) { size_t o=(size_t)sd_lbav[d]*512+i/4; if(o<img[d].size()) img[d][o]=top->sd_buff_din[d]; }
            }
            if (++sd_cnt[d] > 512*4+100) { top->sd_ack &= ~(1<<d); top->sd_buff_wr=0; sd_state[d]=2; sd_cnt[d]=0; }
            break; }
        case 2:
            if (++sd_cnt[d] > 100) sd_state[d]=0;
            break;
        }
    }
}

// ---------------------------------------------------------------- text screen (from video RAM)
static std::vector<std::string> screen_lines(int *pw=nullptr) {
    auto r = top->rootp;
    int sy = r->osborne1__DOT__scroll_y;
    int pa = r->osborne1__DOT__video_pia__DOT__ora;
    int col0 = ((pa>>1)+0x0B)&0x7f;
    int w=52;
    if (r->osborne1__DOT__sp_hires) { w=104; col0=(((pa>>1)&0x60)+(r->osborne1__DOT__sp_hcleft?0x09:0x01)+0x17)&0x7f; }
    if (pw) *pw=w;
    std::vector<std::string> v;
    for (int y=0;y<24;y++){
        std::string line; int row=((sy+y)&31)<<7;
        for (int x=0;x<w;x++){ int c=r->osborne1__DOT__ram[0xF000|row|((col0+x)&0x7f)]&0x7f; line+=(c>=32&&c<127)?(char)c:(c?'#':' ');}
        v.push_back(line);
    }
    return v;
}
static std::string screen_text() { std::string s; for (auto &l: screen_lines()) { s+=l; s+='\n'; } return s; }

static void dump_text(FILE *out) {
    auto r = top->rootp; int w;
    auto v=screen_lines(&w);
    fprintf(out,"---- screen (scroll_y=%d rom_mode=%d cols=%d) ----\n", r->osborne1__DOT__scroll_y, r->osborne1__DOT__rom_mode, w);
    for (auto &l: v) fprintf(out,"|%s|\n",l.c_str());
}

// ---------------------------------------------------------------- virtual serial terminal
static int ser_bitclk() { // clk_sys cycles per bit for jumper 0 and the ACIA divider
    int cr = top->rootp->osborne1__DOT__acia__DOT__cr;
    int div = (cr&3)==0 ? 1 : (cr&3)==1 ? 16 : 64;
    return 1664*div;
}
static void ser_frame_fmt(int &bits, int &par, int &odd, int &stops) {
    int w=(top->rootp->osborne1__DOT__acia__DOT__cr>>2)&7;
    static const int B[8]={7,7,7,7,8,8,8,8}, Pa[8]={1,1,1,1,0,0,1,1}, O[8]={0,1,0,1,0,0,0,1}, S[8]={2,2,1,1,2,1,1,1};
    bits=B[w]; par=Pa[w]; odd=O[w]; stops=S[w];
}
static std::string ser_out; static int stx_state=0; static uint64_t stx_next=0; static int stx_bit=0, stx_val=0, old_txd=1;
static void ser_tx_monitor() {
    int txd = top->ser_txd;
    if (stx_state==0) { if (old_txd && !txd) { stx_state=1; stx_next=clk_cnt+ser_bitclk()*3/2; stx_bit=0; stx_val=0; } }
    else if (clk_cnt>=stx_next) {
        int bits,par,odd,stops; ser_frame_fmt(bits,par,odd,stops);
        if (stx_bit<bits) { stx_val|=txd<<stx_bit; stx_bit++; stx_next+=ser_bitclk(); }
        else { char c=stx_val&0x7f; ser_out.push_back(c); stx_state=0; }
    }
    old_txd=txd;
}
static std::vector<std::pair<double,std::string>> ser_script; static size_t ss_i=0; static std::string ser_pend; static size_t sp_i=0;
static std::vector<int> srx_frame; static size_t srx_pos=0; static uint64_t srx_next=0;
static void ser_rx_driver() {
    double t=clk_cnt/CLK;
    if (ss_i<ser_script.size() && t>=ser_script[ss_i].first && sp_i>=ser_pend.size() && srx_pos>=srx_frame.size()) { ser_pend=ser_script[ss_i].second; sp_i=0; ss_i++; }
    if (srx_pos>=srx_frame.size()) {
        top->ser_rxd=1;
        if (sp_i<ser_pend.size() && clk_cnt>=srx_next) {
            int bits,par,odd,stops; ser_frame_fmt(bits,par,odd,stops);
            int c=(unsigned char)ser_pend[sp_i++]; if(c=='\n') c='\r';
            srx_frame.clear(); srx_frame.push_back(0); int p=0;
            for(int i=0;i<bits;i++){ int b=(c>>i)&1; p^=b; srx_frame.push_back(b);}
            if(par) srx_frame.push_back(p^odd);
            for(int i=0;i<stops;i++) srx_frame.push_back(1);
            srx_frame.push_back(1); srx_frame.push_back(1);
            srx_pos=0; srx_next=clk_cnt;
        }
    } else if (clk_cnt>=srx_next) {
        top->ser_rxd=srx_frame[srx_pos++]; srx_next=clk_cnt+ser_bitclk();
        if (srx_pos>=srx_frame.size()) srx_next=clk_cnt+(uint64_t)(CLK*0.02);
    }
}

// ---------------------------------------------------------------- keyboard
static int ps2_toggle=0;
static void key(int code, bool ext, bool press) {
    ps2_toggle^=1;
    top->ps2_key = (ps2_toggle<<10) | (press<<9) | (ext<<8) | code;
}

// One PS/2 make/break, or a pause
struct KEv { int code; bool ext, press; int pause_ms; };

// US PS/2 set 2: unshifted and shifted characters
static bool ascii_key(char ch, int &code, bool &shift) {
    static const int letters[26]={0x1C,0x32,0x21,0x23,0x24,0x2B,0x34,0x33,0x43,0x3B,0x42,0x4B,0x3A,0x31,0x44,0x4D,0x15,0x2D,0x1B,0x2C,0x3C,0x2A,0x1D,0x22,0x35,0x1A};
    static const int digits[10]={0x45,0x16,0x1E,0x26,0x25,0x2E,0x36,0x3D,0x3E,0x46};
    static const char *sh_digits=")!@#$%^&*(";
    shift=false;
    if (ch>='a'&&ch<='z') { code=letters[ch-'a']; return true; }
    if (ch>='A'&&ch<='Z') { code=letters[ch-'A']; shift=true; return true; }
    if (ch>='0'&&ch<='9') { code=digits[ch-'0']; return true; }
    if (ch) if (const char *p=strchr(sh_digits,ch)) { code=digits[p-sh_digits]; shift=true; return true; }
    struct M { char c; int code; bool sh; };
    static const M m[]={{'\n',0x5A,0},{'\r',0x5A,0},{' ',0x29,0},{'\t',0x0D,0},{'\x1b',0x76,0},
        {'-',0x4E,0},{'_',0x4E,1},{'=',0x55,0},{'+',0x55,1},{'[',0x54,0},{'{',0x54,1},{']',0x5B,0},{'}',0x5B,1},
        {'\\',0x5D,0},{'|',0x5D,1},{';',0x4C,0},{':',0x4C,1},{'\'',0x52,0},{'"',0x52,1},{',',0x41,0},{'<',0x41,1},
        {'.',0x49,0},{'>',0x49,1},{'/',0x4A,0},{'?',0x4A,1},{'`',0x0E,0},{'~',0x0E,1}};
    for (auto &e: m) if (e.c==ch) { code=e.code; shift=e.sh; return true; }
    return false;
}

static void push_tap(std::vector<KEv> &ev, int code, bool ext, bool shift, bool ctrl) {
    if (ctrl)  ev.push_back({0x14,false,true,0});
    if (shift) ev.push_back({0x12,false,true,0});
    ev.push_back({code,ext,true,0});
    ev.push_back({code,ext,false,0});
    if (shift) ev.push_back({0x12,false,false,0});
    if (ctrl)  ev.push_back({0x14,false,false,0});
}

static std::vector<KEv> parse_keys(const std::string &s) {
    std::vector<KEv> ev;
    for (size_t i=0;i<s.size();i++) {
        char ch=s[i];
        if (ch=='\\' && i+1<s.size()) { // C-style escapes, so scripts can say "DIR\n"
            char n=s[++i];
            ch = n=='n'||n=='r' ? '\n' : n=='e' ? '\x1b' : n=='t' ? '\t' : n;
            int c; bool sh; if (!ascii_key(ch,c,sh)) { fprintf(stderr,"no key for \\%c\n",n); exit(3); }
            push_tap(ev,c,false,sh,false); continue;
        }
        if (ch=='{' && i+1<s.size() && s[i+1]=='{') { push_tap(ev,0x54,false,true,false); i++; continue; }
        if (ch=='{') {
            size_t e=s.find('}',i); if (e==std::string::npos) { fprintf(stderr,"bad key token in %s\n",s.c_str()); exit(3); }
            std::string t=s.substr(i+1,e-i-1); i=e;
            if (t=="ESC") push_tap(ev,0x76,false,false,false);
            else if (t=="RET"||t=="CR") push_tap(ev,0x5A,false,false,false);
            else if (t=="TAB") push_tap(ev,0x0D,false,false,false);
            else if (t=="BS")  push_tap(ev,0x66,false,false,false);
            else if (t=="SP")  push_tap(ev,0x29,false,false,false);
            else if (t=="UP")    push_tap(ev,0x75,true,false,false);
            else if (t=="DOWN")  push_tap(ev,0x72,true,false,false);
            else if (t=="LEFT")  push_tap(ev,0x6B,true,false,false);
            else if (t=="RIGHT") push_tap(ev,0x74,true,false,false);
            else if (t=="F10")   push_tap(ev,0x09,false,false,false);
            else if (t=="LOCK")  push_tap(ev,0x58,false,false,false);
            else if (t.size()==2 && t[0]=='^') { int c; bool sh; if(!ascii_key(tolower(t[1]),c,sh)) { fprintf(stderr,"bad ctrl key %s\n",t.c_str()); exit(3);} push_tap(ev,c,false,false,true); }
            else if (t.size()>2 && t[0]=='P' && t[1]==' ') ev.push_back({0,false,false,atoi(t.c_str()+2)*100});
            else { fprintf(stderr,"unknown key token {%s}\n",t.c_str()); exit(3); }
            continue;
        }
        int c; bool sh;
        if (!ascii_key(ch,c,sh)) { fprintf(stderr,"no key for character 0x%02x\n",(unsigned char)ch); exit(3); }
        push_tap(ev,c,false,sh,false);
    }
    return ev;
}

// ---------------------------------------------------------------- script steps
struct Step { int kind; double t; std::string text, keys; }; // kind 0 = at time, 1 = wait for text

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    top = new Vosborne1;
    double secs = 6.0, settle = 0.5, idle = 0, wsettle = 0;
    std::vector<std::string> stopons; std::string stop_why;
    int screenpac = 0;
    std::string save_fn, load_fn, until;
    std::string romdir = getenv("OSB_ROMS") ? getenv("OSB_ROMS") : ROMDIR;
    std::vector<std::string> expects;
    std::vector<Step> steps;
    std::vector<Step> ons;       // one-shot triggers (kind becomes 1 once fired)
    std::vector<std::pair<double,std::string>> shots;
    for (int i=1;i<argc;i++){
        auto need=[&](int n){ if(i+n>=argc){ fprintf(stderr,"%s needs %d argument(s)\n",argv[i],n); exit(3);} };
        if(!strcmp(argv[i],"-a")) { need(1); imgname[0]=argv[++i]; }
        else if(!strcmp(argv[i],"-b")) { need(1); imgname[1]=argv[++i]; }
        else if(!strcmp(argv[i],"-v")) { need(1); trace=atoi(argv[++i]); }
        else if(!strcmp(argv[i],"-f")) { need(2); ftrace_from=atof(argv[i+1]); ftrace_to=atof(argv[i+2]); i+=2; }
        else if(!strcmp(argv[i],"-s")) { need(2); ser_script.push_back({atof(argv[i+1]),argv[i+2]}); i+=2; }
        else if(!strcmp(argv[i],"-p")) screenpac=1;
        else if(!strcmp(argv[i],"-roms")) { need(1); romdir=argv[++i]; }
        else if(!strcmp(argv[i],"-save")) { need(1); save_fn=argv[++i]; }
        else if(!strcmp(argv[i],"-load")) { need(1); load_fn=argv[++i]; }
        else if(!strcmp(argv[i],"-t")) { need(1); secs=atof(argv[++i]); }
        else if(!strcmp(argv[i],"-k")) { need(2); steps.push_back({0,atof(argv[i+1]),"",argv[i+2]}); i+=2; }
        else if(!strcmp(argv[i],"-on")) { need(2); ons.push_back({0,0,argv[i+1],argv[i+2]}); i+=2; }
        else if(!strcmp(argv[i],"-w")) { need(2); steps.push_back({1,0,argv[i+1],argv[i+2]}); i+=2; }
        else if(!strcmp(argv[i],"-shot")) { need(2); shots.push_back({atof(argv[i+1]),argv[i+2]}); i+=2; }
        else if(!strcmp(argv[i],"-until")) { need(1); until=argv[++i]; }
        else if(!strcmp(argv[i],"-wsettle")) { need(1); wsettle=atof(argv[++i]); }
        else if(!strcmp(argv[i],"-idle")) { need(1); idle=atof(argv[++i]); }
        else if(!strcmp(argv[i],"-stopon")) { need(1); stopons.push_back(argv[++i]); }
        else if(!strcmp(argv[i],"-settle")) { need(1); settle=atof(argv[++i]); }
        else if(!strcmp(argv[i],"-expect")) { need(1); expects.push_back(argv[++i]); }
        else if(!strcmp(argv[i],"-o")) { need(1); outdir=argv[++i]; mkdir(outdir.c_str(),0755); }
        else { fprintf(stderr,"unknown option %s\n",argv[i]); return 3; }
    }
    for (int d=0;d<2;d++) if(!imgname[d].empty()){
        FILE*f=fopen(imgname[d].c_str(),"rb"); if(!f){ fprintf(stderr,"cannot open %s\n",imgname[d].c_str()); return 3; }
        fseek(f,0,SEEK_END); long n=ftell(f); rewind(f); img[d].resize(n);
        if (fread(img[d].data(),1,n,f)!=(size_t)n) { fprintf(stderr,"short read %s\n",imgname[d].c_str()); return 3; }
        fclose(f);
    }
    top->screenpac=screenpac;
    top->serial_cfg=0; top->ser_rxd=1; top->ser_cts_n=0; top->ser_dcd_n=0; top->ser_ri_n=1;
    if (!load_fn.empty()) {
        VerilatedRestore is; is.open(load_fn.c_str()); is >> *top;
        uint64_t c; is.read(&c, sizeof(c)); clk_cnt=c; is.read(&ps2_toggle, sizeof(ps2_toggle)); is.close();
        for (int d=0;d<2;d++) if(!imgname[d].empty()) { std::string o=imgname[d]+".out"; FILE*f=fopen(o.c_str(),"rb"); if(f){ size_t n=fread(img[d].data(),1,img[d].size(),f); (void)n; fclose(f);} }
        top->screenpac=screenpac;
    } else {
        top->reset=1; for(int i=0;i<100;i++) tick();
        // the ROMs, written through the same port MiSTer uses for boot0.rom / boot1.rom
        for (int r=0;r<2;r++) {
            std::string fn=romdir+(r?"/boot1.rom":"/boot0.rom");
            FILE*f=fopen(fn.c_str(),"rb"); if(!f){ fprintf(stderr,"cannot open %s (unzip osborne.zip there, or use -roms)\n",fn.c_str()); return 3; }
            unsigned char b[4096]; size_t n=fread(b,1,r?2048:4096,f); fclose(f);
            top->rom_chr=r;
            for (size_t a=0;a<n;a++) { top->rom_addr=a; top->rom_data=b[a]; top->rom_wr=1; tick(); }
            top->rom_wr=0; tick();
        }
        top->reset=0;
        for (int d=0;d<2;d++) if(img[d].size()) {
            top->img_size=img[d].size(); top->img_readonly=0; top->img_mounted=1<<d;
            for(int i=0;i<16;i++) tick(); top->img_mounted=0; for(int i=0;i<16;i++) tick();
        }
    }

    const uint64_t end=(uint64_t)(secs*CLK);
    const uint64_t KEY_GAP=(uint64_t)(CLK*0.04); // between key events (> 2 keyboard scans)
    size_t si=0;                 // next step
    std::vector<KEv> pending; size_t pi=0; uint64_t next_key=0;
    size_t shi=0;
    bool stopped_early=false;
    std::string scr;             // screen text, refreshed every frame
    uint64_t last_change=0;      // when it last changed
    const uint64_t SETTLE=(uint64_t)(CLK*settle);
    while (clk_cnt < end) {
        tick(); sd_service(); ser_tx_monitor(); ser_rx_driver();
        bool fresh=false;
        if (new_frame) { new_frame=false; std::string n=screen_text(); if (n!=scr) { scr=n; last_change=clk_cnt; } fresh=true; }
        double t = clk_cnt/CLK;
        if (pi>=pending.size() && fresh) for (auto &o: ons) if (!o.kind && scr.find(o.text)!=std::string::npos) {
            printf("%.2f on \"%s\"\n", t, o.text.c_str());
            o.kind=1; pending=parse_keys(o.keys); pi=0; next_key=clk_cnt; break;
        }
        if (pi>=pending.size() && si<steps.size()) {
            Step &s=steps[si]; bool go;
            if (s.kind==0) go = t>=s.t;
            else           go = fresh && clk_cnt-last_change>=(uint64_t)(CLK*wsettle) && scr.find(s.text)!=std::string::npos;
            if (go) {
                if (s.kind) printf("%.2f step %zu: saw \"%s\"\n", t, si+1, s.text.c_str());
                else        printf("%.2f step %zu: time %.2f\n", t, si+1, s.t);
                pending=parse_keys(s.keys); pi=0; next_key=clk_cnt; si++;
            }
        }
        if (pi<pending.size() && clk_cnt>=next_key) {
            KEv &e=pending[pi++];
            if (e.pause_ms) next_key=clk_cnt+(uint64_t)(CLK*e.pause_ms/1000.0);
            else { key(e.code,e.ext,e.press); next_key=clk_cnt+KEY_GAP; }
        }
        if (shi<shots.size() && t>=shots[shi].first) { save_png(P(shots[shi].second+".png")); shi++; }
        if (fresh && idle>0 && pi>=pending.size() && clk_cnt-last_change>=(uint64_t)(CLK*idle)) { stopped_early=true; stop_why=" (idle)"; break; }
        if (fresh) { bool hit=false; for (auto &x: stopons) if (scr.find(x)!=std::string::npos) { stop_why=" (saw \""+x+"\")"; hit=true; }
                     if (hit) { stopped_early=true; break; } }
        if (fresh && !until.empty() && si>=steps.size() && pi>=pending.size() && clk_cnt-last_change>=SETTLE
            && scr.find(until)!=std::string::npos) { stopped_early=true; stop_why=" (until matched)"; break; }
    }
    double tend=clk_cnt/CLK;

    dump_text(stdout);
    { FILE*f=fopen(P("screen.txt").c_str(),"w"); if(f){ dump_text(f); fclose(f);} }
    { FILE*f=fopen(P("ram.bin").c_str(),"wb"); if(f){ for(int i=0;i<65536;i++) fputc(top->rootp->osborne1__DOT__ram[i],f); fclose(f);} }
    save_pgm(P("frame.pgm"));
    save_png(P("frame.png"));
    if (!ser_out.empty()) printf("---- serial TX ----\n%s\n-------------------\n", ser_out.c_str());
    for (int d=0;d<2;d++) if(img[d].size()){ std::string o=imgname[d]+".out"; FILE*f=fopen(o.c_str(),"wb"); if(f){ fwrite(img[d].data(),1,img[d].size(),f); fclose(f);} }
    if (!save_fn.empty()) { VerilatedSave os; os.open(save_fn.c_str()); os << *top; uint64_t c=clk_cnt; os.write(&c,sizeof(c)); os.write(&ps2_toggle,sizeof(ps2_toggle)); os.close(); }

    // verdict
    std::string fin=screen_text();
    int rc=0; std::string why;
    if (si<steps.size()) { rc=2; why="step "+std::to_string(si+1)+" never ran"+(steps[si].kind?" (waiting for \""+steps[si].text+"\")":""); }
    for (auto &e: expects) if (fin.find(e)==std::string::npos) { if(!rc) rc=1; why+=(why.empty()?"":"; ")+std::string("missing \"")+e+"\""; }
    printf("RESULT %s t=%.2f frames=%d steps=%zu/%zu%s%s%s\n", rc?"FAIL":"PASS", tend, frames, si, steps.size(),
           stopped_early?stop_why.c_str():"", why.empty()?"":" : ", why.c_str());
    delete top; return rc;
}
