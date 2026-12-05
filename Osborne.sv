//============================================================================
//
//  This program is free software; you can redistribute it and/or modify it
//  under the terms of the GNU General Public License as published by the Free
//  Software Foundation; either version 2 of the License, or (at your option)
//  any later version.
//
//  This program is distributed in the hope that it will be useful, but WITHOUT
//  ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
//  more details.
//
//  You should have received a copy of the GNU General Public License along
//  with this program; if not, write to the Free Software Foundation, Inc.,
//  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
//
//============================================================================

module emu
(
	`include "sys/emu_ports.vh"
);

///////// Default values for ports not used in this core /////////

assign ADC_BUS  = 'Z;
assign USER_OUT = '1;
assign {SD_SCK, SD_MOSI, SD_CS} = 'Z;
assign {SDRAM_DQ, SDRAM_A, SDRAM_BA, SDRAM_CLK, SDRAM_CKE, SDRAM_DQML, SDRAM_DQMH, SDRAM_nWE, SDRAM_nCAS, SDRAM_nRAS, SDRAM_nCS} = 'Z;
assign {DDRAM_CLK, DDRAM_BURSTCNT, DDRAM_ADDR, DDRAM_DIN, DDRAM_BE, DDRAM_RD, DDRAM_WE} = '0;  

assign VGA_F1 = 0;
assign VGA_SCALER  = 0;
assign VGA_DISABLE = 0;
assign HDMI_FREEZE = 0;
assign HDMI_BLACKOUT = 0;
assign HDMI_BOB_DEINT = 0;

assign AUDIO_S   = 0;
assign AUDIO_MIX = 0;
assign AUDIO_L   = {1'b0, speaker, 14'd0};
assign AUDIO_R   = AUDIO_L;

assign LED_POWER = 0;
assign BUTTONS   = 0;

//////////////////////////////////////////////////////////////////


`include "build_id.v" 
// OSD layout: ~/dev2 osd-standard.md (media + Load ROM, P1 Machine, P2 Video, Apply and reset)
// and video-standard.md (P2 rows). Status bits in use: 0, 4:3, 10:7, 11, 14:12, 122:121, 124:123
// (6:5 was the old 4-value Scandoubler Fx; left unused).
localparam CONF_STR = {
	"Osborne;UART1200:300:2400:600:4800:9600:2600:650;",
	"-;",
	"S0,IMGDSK,Pri. drive A:;",
	"S1,IMGDSK,Drive B:;",
	"F1,ROMBIN,Load ROM;",
	"-;",
	"P1,Machine;",
	"P2,Video;",
	"-;",
	"h0-,Changes pending;",
	"R[0],Apply and reset;",
	"I,F10 = Osborne RESET key;",

	"P1O[10],SCREEN-PAC (104 col),Off,On;",
	"P1O[8:7],Serial speed,300/1200,600/2400,1200/4800,2400/9600;",
	"P1O[9],Serial handshake,Off,On;",
	"P1-;",
	"P1T[11],RESET key (NMI);",

	"P2O[4:3],Phosphor,Green,Amber,White;",
	"P2-;",
	"P2O[122:121],Aspect ratio,Original,Full Screen,[ARC1],[ARC2];",
	"P2O[124:123],Scale,Normal,V-Integer,Narrower HV-Integer,Wider HV-Integer;",
	"P2O[14:12],Scandoubler Fx,None,HQ2x,CRT 25%,CRT 50%,CRT 75%;",

	"v,0;",
	"V,v",`BUILD_DATE
};

wire         forced_scandoubler;
wire   [1:0] buttons;
wire [127:0] status;
wire  [10:0] ps2_key;
wire  [21:0] gamma_bus;

wire  [1:0] img_mounted;
wire        img_readonly;
wire [63:0] img_size;
wire [31:0] sd_lba[2];
wire  [1:0] sd_rd, sd_wr, sd_ack;
wire  [8:0] sd_buff_addr;
wire  [7:0] sd_buff_dout;
wire  [7:0] sd_buff_din[2];
wire        sd_buff_wr;

hps_io #(.CONF_STR(CONF_STR), .VDNUM(2)) hps_io
(
	.clk_sys(clk_sys),
	.HPS_BUS(HPS_BUS),
	.EXT_BUS(),
	.gamma_bus(gamma_bus),

	.forced_scandoubler(forced_scandoubler),

	.buttons(buttons),
	.status(status),
	.status_menumask({15'd0, pending}),

	.ps2_key(ps2_key),
	.ps2_kbd_led_use(3'b001),           // the core drives the Caps Lock LED
	.ps2_kbd_led_status({2'b00, alpha_led}),

	.img_mounted(img_mounted),
	.img_readonly(img_readonly),
	.img_size(img_size),
	.sd_lba(sd_lba),
	.sd_blk_cnt('{6'd0, 6'd0}),
	.sd_rd(sd_rd),
	.sd_wr(sd_wr),
	.sd_ack(sd_ack),
	.sd_buff_addr(sd_buff_addr),
	.sd_buff_dout(sd_buff_dout),
	.sd_buff_din(sd_buff_din),
	.sd_buff_wr(sd_buff_wr),

	.ioctl_download(ioctl_download),
	.ioctl_index(ioctl_index),
	.ioctl_wr(ioctl_wr),
	.ioctl_addr(ioctl_addr),
	.ioctl_dout(ioctl_dout),
	.ioctl_wait(1'b0)
);

wire        ioctl_download, ioctl_wr;
wire [15:0] ioctl_index;
wire [26:0] ioctl_addr;
wire  [7:0] ioctl_dout;
// The ROMs are not in the core. At core start MiSTer sends games/Osborne/boot0.rom (index 0x00,
// the 4 KB BIOS) and boot1.rom (index 0x40, the 2 KB character generator). Load ROM in the OSD
// is F1 (index 1, any extension in bits 7:6): another BIOS for this session.
wire boot_ld  = ioctl_index[5:0] == 6'd0;
wire osd_ld   = ioctl_index[5:0] == 6'd1;
wire rom_load = ioctl_download & (boot_ld | osd_ld);
wire rom_chr  = boot_ld & (ioctl_index[7:6] == 2'd1);
wire rom_ok   = osd_ld | (ioctl_index[7:6] <= 2'd1);   // ignore boot2/boot3.rom

///////////////////////   CLOCKS   ///////////////////////////////

wire clk_sys, clk_vid;
pll pll
(
	.refclk(CLK_50M),
	.rst(0),
	.outclk_0(clk_sys),
	.outclk_1(clk_vid)
);

reg reset;
always @(posedge clk_sys) reset <= RESET | status[0] | buttons[1] | rom_load;

// Settings that wait for Apply and reset (osd-standard.md rule 1): only SCREEN-PAC, an add-on
// board the BIOS looks for at boot. Phosphor, serial and the video rows act at once.
reg [127:0] cfg;
always @(posedge clk_sys) if(reset) cfg <= status;
wire pending = status[10] != cfg[10];

// OSD RESET key: an NMI like F10, held ~10 ms so the CPU sees it
reg [18:0] nmi_cnt;
always @(posedge clk_sys) begin
	if(reset) nmi_cnt <= 0;
	else if(status[11]) nmi_cnt <= '1;
	else if(nmi_cnt) nmi_cnt <= nmi_cnt - 1'd1;
end

//////////////////////////////////////////////////////////////////

wire HBlank, HSync, VBlank, VSync;
wire ce_pix;
wire [7:0] video;
wire speaker;
wire [1:0] fdd_led;
wire       alpha_led;
wire ser_rts_n;

// UART de MiSTer: líneas de módem activas a nivel alto
assign UART_RTS = ~ser_rts_n;
assign UART_DTR = 1;

osborne1 osborne1
(
	.clk_sys(clk_sys),
	.clk_vid(clk_vid),
	.reset(reset),

	.screenpac(cfg[10]),
	.nmi_btn(|nmi_cnt),

	.rom_wr(rom_load & rom_ok & ioctl_wr & ~|ioctl_addr[26:12]),
	.rom_chr(rom_chr),
	.rom_addr(ioctl_addr[11:0]),
	.rom_data(ioctl_dout),

	.ps2_key(ps2_key),
	.alpha_led(alpha_led),

	.ce_pix(ce_pix),
	.hsync(HSync),
	.vsync(VSync),
	.hblank(HBlank),
	.vblank(VBlank),
	.video(video),

	.speaker(speaker),

	.serial_cfg(status[8:7]),
	.ser_rxd(UART_RXD),
	.ser_txd(UART_TXD),
	.ser_cts_n(~(UART_CTS | ~status[9])),
	.ser_dcd_n(~(UART_DSR | ~status[9])),
	.ser_ri_n(1'b1),
	.ser_rts_n(ser_rts_n),

	.img_mounted(img_mounted),
	.img_readonly(img_readonly),
	.img_size(img_size),
	.sd_lba(sd_lba),
	.sd_rd(sd_rd),
	.sd_wr(sd_wr),
	.sd_ack(sd_ack),
	.sd_buff_addr(sd_buff_addr),
	.sd_buff_dout(sd_buff_dout),
	.sd_buff_din(sd_buff_din),
	.sd_buff_wr(sd_buff_wr),

	.fdd_led(fdd_led)
);

assign LED_DISK  = {1'b0, |fdd_led};
assign LED_USER  = |fdd_led;

// Color del fósforo
wire [1:0] phos = status[4:3];
wire [7:0] R = (phos == 1) ? video : (phos == 2) ? video : {1'b0, video[7:1]} - {3'b0, video[7:3]};
wire [7:0] G = (phos == 1) ? {1'b0, video[7:1]} + {2'b0, video[7:2]} : video;
wire [7:0] B = (phos == 2) ? video : {2'b0, video[7:2]};

// Video: video-standard.md. Picture: 832 x 240 active (15.9744 MHz pixel clock, 15.6 kHz, 60 Hz).
// Original aspect = hsize x PAR : vsize, PAR = 6.1364 / 15.9744 MHz (NTSC square-pixel rate):
//   832 x (135/22) / 15.9744 : 240 = 1875 : 1408 (1.3317; the 52.08 us line is almost the full
//   52.15 us raster, so it is 0.1 % narrower than 4:3).
// No Vertical crop: all 240 lines are picture (24 rows x 10).
wire [1:0] ar  = status[122:121];
wire [2:0] sfx = status[14:12];           // 0 None, 1 HQ2x, 2-4 CRT 25/50/75%
wire [2:0] sl  = sfx ? sfx - 3'd1 : 3'd0;
assign VGA_SL = sl[1:0];

assign CLK_VIDEO = clk_vid;               // 4 x the pixel rate

video_mixer #(.LINE_LENGTH(840), .GAMMA(1)) video_mixer
(
	.CLK_VIDEO(CLK_VIDEO),
	.CE_PIXEL(CE_PIXEL),
	.ce_pix(ce_pix),

	.scandoubler(sfx != 3'd0 || forced_scandoubler),
	.hq2x(sfx == 3'd1),
	.gamma_bus(gamma_bus),

	.R(R),
	.G(G),
	.B(B),

	.HSync(HSync),
	.VSync(VSync),
	.HBlank(HBlank),
	.VBlank(VBlank),

	.HDMI_FREEZE(HDMI_FREEZE),
	.freeze_sync(),

	.VGA_R(VGA_R),
	.VGA_G(VGA_G),
	.VGA_B(VGA_B),
	.VGA_VS(VGA_VS),
	.VGA_HS(VGA_HS),
	.VGA_DE(VGA_DE)
);

video_freak video_freak
(
	.CLK_VIDEO(CLK_VIDEO),
	.CE_PIXEL(CE_PIXEL),
	.VGA_VS(VGA_VS),
	.HDMI_WIDTH(HDMI_WIDTH),
	.HDMI_HEIGHT(HDMI_HEIGHT),
	.VGA_DE(),
	.VIDEO_ARX(VIDEO_ARX),
	.VIDEO_ARY(VIDEO_ARY),

	.VGA_DE_IN(VGA_DE),
	.ARX((!ar) ? 12'd1875 : (ar - 1'd1)),
	.ARY((!ar) ? 12'd1408 : 12'd0),
	.CROP_SIZE(12'd0),
	.CROP_OFF(5'd0),
	.SCALE({1'b0, status[124:123]})
);

endmodule
