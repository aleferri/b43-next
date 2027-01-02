/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Board profiles shared by the two suites.
 *
 * Each suite mounts the profile its own way: `unit` has a stub struct
 * ssbn_sprom, `integration` the real one from the kernel headers, and the
 * field names coincide because bcma/include/ssb-next/ssbn.h adds the rev-11
 * fields with those names.
 */
#ifndef B43_TEST_BOARD_PROFILE_H_
#define B43_TEST_BOARD_PROFILE_H_

/* Board profile. Extend when adding more targets (DSL-3580L is identical
 * to D6220 chip-wise; agcombo needs num_cores=3, coremask=0x7). */
struct board_profile {
	const char *name;
	u16 chip_id;
	/* chiprev and PCI deviceid, from `wl revinfo`: b43 reads the second to
	 * decide the bands, and the integration suite mounts them on chipinfo and
	 * host_pci. */
	u8  chip_rev;
	u16 pci_device;
	u8  radio_rev;
	u16 radio_ver;
	u8  phy_rev;
	u8  num_cores;
	u8  coremask;
	u8  rxchain;
	u8  subband5gver;
	/* Raw words of the FEM/PA block, as read from the SROM dumps. */
	u16 fem_cfg1;
	u16 fem_cfg2;
	/* Raw temperature words: 87 (tempthresh, tempoffset) and 92
	 * (phycal_tempdelta, temps_period, temps_hysteresis). */
	u16 thermal;
	u16 tempdelta;
	u16 tssifloor5g[4];
	/* Per-core pa5ga (3 cores), 12 u16 = 4 groups (5g band) x 3 (a1,b0,b1).
	 * From the router's NVRAM file, keys pa5ga0/pa5ga1/pa5ga2. If all 0,
	 * mount_board leaves pa5ga = 0 (the caller falls back on pwrdet_def).
	 */
	u16 pa5ga[3][12];
	/* maxp5ga per-core (3 core), 4 sub-band u8. NVRAM keys maxp5ga{0,1,2}.
	 * Drives the per-core max TX index (maxp5ga[grp] - margin). */
	u8 maxp5ga[3][4];
	/* Antenna gain, raw NVRAM encoding (agbg0, aga0): whole dB in bits
	 * [5:0], quarter dB in bits [7:6]. The 5 GHz value is what the
	 * regulatory ceiling subtracts from an EIRP limit; on the d6220 and
	 * agcombo aga0..2 are all 133, so which of the three wl reads does not
	 * matter there. */
	u8 antgain_raw[2];
	/*
	 * ChipCommon at reset, as bcma's chipcommon and PMU init read it:
	 * capabilities, capabilities_ext, chipstatus and pmucapabilities.
	 * Zero leaves the PMU out of the harness's bcma init. macbook and
	 * archer: their own attach captures. agcombo and tg789: the MacBook's,
	 * chipstatus included, so their PMU branch (bit 5) is the MacBook's.
	 */
	u32 cc_caps, cc_capext, cc_chipstatus, pmu_caps;
	/* Power-detector offsets per chain, one nibble per pa5g sub-band; NVRAM
	 * pdoffset40ma{0,1,2} and pdoffset80ma{0,1,2}; at 2.4 GHz one 4-bit
	 * value per chain, pdoffset2g40ma{0,1,2}, unused when
	 * pdoffset2g40mvalid is set. Feed table 0x21. */
	u16 pdoffset40ma[3];
	u16 pdoffset80ma[3];
	u8 pdoffset2g40ma[3];
	u8 pdoffset2g40mvalid;
	/* The raw word of SROM rev 12, for table 0x21 on 2.4 GHz. */
	u16 pdoffsetcck;
	/* A word per 5 GHz sub-band of SROM rev 12, for table 0x21 on 5 GHz. */
	u16 pdoffset20in40m5g[5];
	u16 pdoffset40in80m5g[5];
	u16 pdoffset20in80m5g[5];
	/* rpcal2g and rpcal5gb0..3: SROM words 182, 183, 190, 191, 198. */
	u16 rpcal[5];
	/* mcsbw{20,40}5g{l,m,h}po, NVRAM. Index 0 = 5gl, 1 = 5gm, 2 = 5gh. */
	u32 mcsbw5g_po[3][3];	/* [sotto-banda][bw20, bw40, bw80] */
	/* Per-core rxgains_5gl (3 cores). NVRAM keys rxgains5gelnagaina{0,1,2}
	 * and rxgains5gtrisoa{0,1,2}. Used to compute hdr = (elnagain+3)<<1
	 * and gainctx = ((triso+4)<<1)+2 in the noise-shaping Phase 3 body. */
	u8 rxgains_5gl_elnagain[3];
	u8 rxgains_5gl_triso[3];
	/* rxgains5gh per core, with trelnabyp: the SROM boards have the byte
	 * erased, 7/15/1; the R7000 programs it in NVRAM. */
	u8 rxgains_5gh_elnagain[3];
	u8 rxgains_5gh_triso[3];
	u8 rxgains_5gh_trelnabyp[3];
	/* The 2.4 GHz fields, per core: pa2ga (a1, b0, b1) and rxgains 2g. Only
	 * the archer profile carries them; the routers are zero there. */
	u16 pa2ga[3][3];
	/* The four pa2ga words of SROM rev 12, bcm43602 only. */
	u16 pa2ga_r12[3][4];
	/* The same on 5 GHz, four words for each of five sub-bands. */
	u16 pa5ga_r12[3][20];
	u16 pa5ga_r12_bw40[3][20];
	u16 pa5ga_r12_bw80[3][20];
	/* 2.4 GHz power: maxp2ga per core, mcsbw{20,40}2gpo, cckbw202gpo. */
	u8 maxp2ga[3];
	u32 mcsbw2g_po[2];
	u16 cckbw202gpo;
	u8 rxgains_2g_elnagain[3];
	u8 rxgains_2g_triso[3];
	u8 rxgains_2g_trelnabyp[3];
	/* R2069_RCCAL_E/F (radio 0x0414/0x0415) read by rccal in op_init to
	 * derive lpf_cap = ((F-E)*193)>>8. Per-board because it is an analog
	 * measurement, not a constant. */
	u16 rccal_e, rccal_f;
	/* R2069_RCCAL_G (radio 0x0416), read post-apply: dacbuf_cap =
	 * (rccal_g & 0x03e0) >> 5. Per-board analog measurement. */
	u16 rccal_g;
	/* NVRAM macaddr. Consumed by emit_core_shm_macaddr(), which stands in
	 * for the core: board data, not a constant. */
	u8 macaddr[6];
	/* 802.11 core revision and MAC_HW_CAP. Consumed by
	 * emit_core_shm_chipinit(): b43 writes them to shared memory at core
	 * init, the first from dev->dev->core_rev and the second from an MMIO
	 * read of B43_MMIO_MAC_HW_CAP the harness does not model. */
	u16 core_rev;
	u32 mac_hw_cap;
	/* boardflags, boardflags2, boardflags3: SROM words 66-71 on rev 11. */
	u32 boardflags, boardflags2, boardflags3;
	/* LED behaviour per GPIO pin: 0-3 from SROM ledbh0-3 (words 77-78 on
	 * rev 11), 4-15 from NVRAM ledbh4..15. 0xff is "no field", and on
	 * 0-3 it is what selects b43's defaults, as it does the stock
	 * driver's. Consumed by leds.c; the pins end up in b43_gpio_init(). */
	u8 ledbh[16];
	/* Revision of the microcode the board's wl runs; 0 for 7.14's, 928. */
	u16 ucode;
	/* The PHY's type, B43_PHYTYPE_*; 0 for the AC-PHY. */
	u8 phy_type;
	/* The host interface's core, BCMN_CORE_*; 0 for the PCIe2. */
	u16 host_core;
	/*
	 * A board without a SROM: its NVRAM's prefix, the SPROM read from the
	 * dump B43_NVRAM names (nvram/bcm47xx_sprom.c) instead of the fields
	 * above, which are the AC boards'.
	 */
	const char *nvram_prefix;
	/* A station, which mac80211 brings up as one, rather than an AP */
	bool sta;
	/* A SROM on the chip, which bcma reads before b43 probes */
	bool srom;
};

/*
 * D6220 SPROM values from router-data/d6220/wl1_nvram.txt:
 *   subband5gver=0x4
 *   pa5ga0=0xff33,0x175b,0xfd32,0xff23,0x1672,0xfd36,0xff25,0x161d,0xfd4b,0xff2d,0x16c3,0xfd3b
 *   pa5ga1=0xff2e,0x1702,0xfd39,0xff23,0x16ae,0xfd30,0xff44,0x180e,0xfd36,0xff36,0x16b0,0xfd55
 *   pa5ga2=0xff6e,0x15dc,0xfd61,0xff59,0x15be,0xfd49,0xff5d,0x15f7,0xfd4a,0xff3d,0x1560,0xfd33
 * Per ch36 (5180 MHz) con subband5gver=4 → grp=0, a1/b0/b1 = pa5ga0[0..2].
 */
static const struct board_profile PROFILE_D6220 = {
	/* boardflags, boardflags2, boardflags3 (NVRAM). */
	.boardflags = 0x10000000, .boardflags2 = 0x2, .boardflags3 = 0x0,
	/* rpcal2g, rpcal5gb0..3 = 0, 299, 297, 297, 65342 (NVRAM and SROM). */
	.rpcal = { 0x0000, 0x012b, 0x0129, 0x0129, 0xff3e },
	.name = "d6220", .chip_id = 0x4352, .radio_rev = 4,
	.chip_rev = 0x3, .pci_device = 0x43b3,
	/* macaddr=00:00:00:00:00:03 (wl1_nvram.txt) */
	.macaddr = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x03 },
	/* WLCOREREV and MACHW_L/H as the vendor writes them: cold01 #652-#654 */
	.core_rev = 42, .mac_hw_cap = 0x30518c05,
	/* SROM words 77-78 = 0xffff; NVRAM ledbh10=0x88: gpio 10, active-low,
	 * activity. Together with the gpio 0-2 defaults this is the 0x407
	 * the vendor writes on the chipcommon. */
	.ledbh = { [0] = 0xff, [1] = 0xff, [2] = 0xff, [3] = 0xff,
		   [10] = 0x88 },
	.radio_ver = 0x2069, .phy_rev = 1,
	.num_cores = 3, .coremask = 0x3, .rxchain = 3,
	.subband5gver = 0x4,
	.fem_cfg1     = 0x30a1,
	.fem_cfg2     = 0x00a1,
	.thermal      = 0xffff,
	.tempdelta    = 0xffff,
	/* words 96..99 = 0xffff, masked 0x03ff: field not programmed. */
	.tssifloor5g  = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.pa5ga = {
		{ 0xff33, 0x175b, 0xfd32, 0xff23, 0x1672, 0xfd36,
		  0xff25, 0x161d, 0xfd4b, 0xff2d, 0x16c3, 0xfd3b },
		{ 0xff2e, 0x1702, 0xfd39, 0xff23, 0x16ae, 0xfd30,
		  0xff44, 0x180e, 0xfd36, 0xff36, 0x16b0, 0xfd55 },
		{ 0xff6e, 0x15dc, 0xfd61, 0xff59, 0x15be, 0xfd49,
		  0xff5d, 0x15f7, 0xfd4a, 0xff3d, 0x1560, 0xfd33 },
	},
	/* rxgains5gelnagaina{0,1,2}=3, rxgains5gtrisoa{0,1,2}=6 (NVRAM d6220). */
	.rxgains_5gl_elnagain = { 3, 3, 3 },
	.rxgains_5gl_triso    = { 6, 6, 6 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/* No RETVAL in the d6220 capture (older tracer): the observed TXLPF
	 * write lo=0x50db fixes cap=0xa8, hence F-E=0xdf. Absolute E is taken
	 * as comparator-A 0x0ac7; only the difference feeds the cap. */
	.rccal_e = 0x0ac7, .rccal_f = 0x0ba6,
	/* No RETVAL on d6220: dacbuf_cap 0xe deduced from the observed
	 * 0x0b2e; rccal_g chosen so (g & 0x3e0)>>5 = 0xe. */
	.rccal_g = 0x01c0,
	/* maxp5ga{0,1,2} (NVRAM d6220). */
	.maxp5ga = {
		{ 72, 70, 86, 0 },
		{ 72, 70, 86, 0 },
		{ 76, 76, 76, 76 },
		},
	.antgain_raw = { 71, 133 },
	.pdoffset40ma = { 0x3222, 0x3222, 0x3222 },
	.pdoffset80ma = { 0, 0, 0 },
	.mcsbw5g_po = {
		/* mcsbw{20,40,80}5g{l,m,h}po di wl1_nvram.txt */
		{ 0x20000000, 0x21000000, 0x32222222 },
		{ 0x11111111, 0x10000000, 0x22222222 },
		{ 0x98764200, 0x98764200, 0xa8764222 },
	},
};

static const struct board_profile PROFILE_AGCOMBO = {
	/* boardflags, boardflags2, boardflags3 (NVRAM). */
	.boardflags = 0x10000000, .boardflags2 = 0x2, .boardflags3 = 0x0,
	/* rpcal2g, rpcal5gb0..3 from the agcombo NVRAM. */
	.rpcal = { 0x0000, 0x172b, 0x1823, 0x1021, 0x1c30 },
	.name = "agcombo", .chip_id = 0x4360, .radio_rev = 4,
	.cc_caps = 0x58680001, .cc_capext = 0x00000003,
	.cc_chipstatus = 0x0000024d, .pmu_caps = 0x10a22b11,
	.chip_rev = 0x3, .pci_device = 0x43a2,
	/* macaddr=00:c0:02:01:07:24 (vd625-agcombo/wl1_nvram.txt) */
	.macaddr = { 0x00, 0xc0, 0x02, 0x01, 0x07, 0x24 },
	.core_rev = 42, .mac_hw_cap = 0x30518c05,
	/*
	 * FEM/PA block synthesized from the agcombo NVRAM with the
	 * canonical masks (SROM11_FEM_CFG1/2): femctrl=6 pdgain=10
	 * tssiposslope=1, the rest zero -- the d6220's values, so the same
	 * words. The agcombo SROM dump in the repo is all zero, so the
	 * source is the NVRAM. Without it the femctrl guard would fire and
	 * the FEM control table would not be written on this board.
	 */
	.fem_cfg1 = 0x30a1, .fem_cfg2 = 0x00a1,
	/* From the NVRAM: tempthresh=255 tempoffset=255, phycal_tempdelta=255
	 * temps_period=15 temps_hysteresis=15, all unprogrammed. */
	.thermal = 0xffff, .tempdelta = 0xffff,
	.tssifloor5g = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.radio_ver = 0x2069, .phy_rev = 1,
	/* NVRAM ledbh10=0x88 as on the D6220. vd625-agcombo/wl1_srom.txt is all zeros
	 * from word 48 on, so ledbh0-3 are not readable there; 0xff follows
	 * the 0x407 the vendor writes, which needs the gpio 0-2 defaults. */
	.ledbh = { [0] = 0xff, [1] = 0xff, [2] = 0xff, [3] = 0xff,
		   [10] = 0x88 },
	.num_cores = 3, .coremask = 0x7, .rxchain = 7,
	.subband5gver = 0x4,
	/* pa5ga{0,1,2} (NVRAM agcombo). */
	.pa5ga = {
		{ 0xff3e, 0x167e, 0xfd20, 0xff80, 0x17e5, 0xfd50,
		  0xff3d, 0x16fd, 0xfd02, 0xff4c, 0x16bb, 0xfd29 },
		{ 0xff4f, 0x1693, 0xfd26, 0xff6a, 0x17a6, 0xfd1e,
		  0xff4c, 0x171f, 0xfd0d, 0xff5a, 0x1724, 0xfd27 },
		{ 0xff70, 0x1805, 0xfd2f, 0xff63, 0x17e4, 0xfd1b,
		  0xff60, 0x17ae, 0xfd1b, 0xff67, 0x1840, 0xfd13 },
	},
	/* Same 5gl values as d6220 (NVRAM agcombo). */
	.rxgains_5gl_elnagain = { 3, 3, 3 },
	.rxgains_5gl_triso    = { 6, 6, 6 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/* Real E/F from the agcombo rescan RETVALs -> cap=0xae. */
	.rccal_e = 0x0adc, .rccal_f = 0x0bc4,
	.rccal_g = 0x01a8,  /* -> dacbuf_cap 0xd */
	/* maxp5ga{0,1,2} (NVRAM agcombo). */
	.maxp5ga = {
		{ 74, 74, 82, 82 },
		{ 74, 74, 82, 82 },
		{ 74, 74, 82, 82 },
		},
	.antgain_raw = { 71, 133 },
	.pdoffset40ma = { 0x3222, 0x3222, 0x3222 },
	.pdoffset80ma = { 0x0100, 0x0100, 0x0100 },
	.mcsbw5g_po = {
		/*
		 * mcsbw{20,40,80}5g{l,m,h}po of vd625-agcombo/wl1_nvram.txt,
		 * which has them in hex. On this board the three widths have
		 * the same word: 5gl and 5gm at 0x88644220, 5gh at 0xcca88440.
		 */
		{ 0x88644220, 0x88644220, 0x88644220 },
		{ 0x88644220, 0x88644220, 0x88644220 },
		{ 0xcca88440, 0xcca88440, 0xcca88440 },
	},
};

/*
 * DSL-3580L: BCM4352 radio (like the D6220) on a BCM6362 SoC, wl 6.30.102.7.
 * NVRAM from router-data/dsl3580l/wl1_nvram.txt: aa5g/txchain/rxchain=3
 * (coremask 0x3, two active cores like the D6220), subband5gver=0x4,
 * maxp5ga{0,1,2}=76,76,76,76, rxgains 5gl elnagain=3/triso=6, pa5ga per-core
 * below. Same chip as the D6220 but older wl, so it is the version witness.
 */
static const struct board_profile PROFILE_DSL = {
	/* boardflags, boardflags2, boardflags3 (NVRAM). */
	.boardflags = 0x10000000, .boardflags2 = 0x2, .boardflags3 = 0x0,
	.name = "dsl", .chip_id = 0x4352, .radio_rev = 4,
	.ucode = 784,
	/* deviceid from router_info.txt's PCI list; wl1's chiprev is in no
	 * dump, it is the D6220's, the same chip. */
	.chip_rev = 0x3, .pci_device = 0x43b3,
	.radio_ver = 0x2069, .phy_rev = 1,
	/* Same SROM words and the same ledbh10=0x88 as the D6220. */
	.ledbh = { [0] = 0xff, [1] = 0xff, [2] = 0xff, [3] = 0xff,
		   [10] = 0x88 },
	.num_cores = 3, .coremask = 0x3, .rxchain = 3,
	.subband5gver = 0x4,
	.fem_cfg1     = 0x30a1,
	.fem_cfg2     = 0x00a1,
	.thermal      = 0xffff,
	.tempdelta    = 0xffff,
	/* words 96..99 = 0xffff, masked 0x03ff: field not programmed. */
	.tssifloor5g  = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.pa5ga = {
		{ 0xff4d, 0x1690, 0xfd24, 0xff59, 0x1710, 0xfd28,
		  0xff52, 0x16fd, 0xfd27, 0xff55, 0x1711, 0xfd20 },
		{ 0xff3f, 0x1607, 0xfd1f, 0xff42, 0x1690, 0xfd21,
		  0xff55, 0x1772, 0xfd1e, 0xff5d, 0x178d, 0xfd1e },
		{ 0xff5a, 0x1729, 0xfd25, 0xff62, 0x175c, 0xfd30,
		  0xff48, 0x1720, 0xfd15, 0xff54, 0x1741, 0xfd21 },
	},
	.rxgains_5gl_elnagain = { 3, 3, 3 },
	.rxgains_5gl_triso    = { 6, 6, 6 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/* Real E/F from the DSL down-to-bss RETVALs -> cap=0xb6 (lo=0x6cdb). */
	.rccal_e = 0x0b39, .rccal_f = 0x0c2b,
	.rccal_g = 0x0186,  /* -> dacbuf_cap 0xc */
	.maxp5ga = {
		{ 76, 76, 76, 76 },
		{ 76, 76, 76, 76 },
		{ 76, 76, 76, 76 },
		},
	.antgain_raw = { 71, 71 },
	.pdoffset40ma = { 0x3222, 0x3222, 0x3222 },
	.pdoffset80ma = { 0, 0, 0 },
	.mcsbw5g_po = {
		/*
		 * mcsbw{20,40,80}5g{l,m,h}po of wl1_nvram.txt, which has them in
		 * decimal. As on the agcombo the three widths have the same word;
		 * 5gm and 5gh also coincide.
		 */
		{ 0xeca86420, 0xeca86420, 0xeca86420 },
		{ 0xcca86420, 0xcca86420, 0xcca86420 },
		{ 0xcca86420, 0xcca86420, 0xcca86420 },
	},
};

/*
 * TG789vac v2: BCM4360 3x3 on wl 7.14.89, the same driverrev as the d6220.
 * Values from router-data/tg789vac-v2/wl1_nvram.txt, checked word by word
 * against wl1_srom_raw.txt: the SROM here is the NVRAM mapped in memory, so
 * the two sources are the same board.
 */
static const struct board_profile PROFILE_TG789 = {
	/* boardflags, boardflags2, boardflags3 (NVRAM). */
	.boardflags = 0x10000000, .boardflags2 = 0x2, .boardflags3 = 0x0,
	.name = "tg789", .chip_id = 0x4360, .radio_rev = 4,
	.cc_caps = 0x58680001, .cc_capext = 0x00000003,
	.cc_chipstatus = 0x0000024d, .pmu_caps = 0x10a22b11,
	.chip_rev = 0x3, .pci_device = 0x43a2,
	/* macaddr=12:13:31:f6:da:77, the map file's placeholder. */
	.macaddr = { 0x12, 0x13, 0x31, 0xf6, 0xda, 0x77 },
	/* corerev 0x2a (wl1_revinfo) and MACHW_L/H as the vendor writes them:
	 * cold01-ch36-bw20 #590-#592. */
	.core_rev = 42, .mac_hw_cap = 0x30518c05,
	/* srom[77-78] = 0xffff and no ledbh in the NVRAM: the vendor drives
	 * only gpios 0-2 (mask 0x7 on GPIO.OE/OUT/CTL, without 0x400). */
	.ledbh = { [0] = 0xff, [1] = 0xff, [2] = 0xff, [3] = 0xff },
	.radio_ver = 0x2069, .phy_rev = 1,
	.num_cores = 3, .coremask = 0x7, .rxchain = 7,
	.subband5gver = 0x4,
	/* srom[85-86]: femctrl=6 tssiposslope=1 like the others, pdgain=19
	 * instead of 10 on both bands. */
	.fem_cfg1     = 0x3131,
	.fem_cfg2     = 0x0131,
	/* tempthresh=120 tempoffset=0; phycal_tempdelta=0 temps_period=5
	 * temps_hysteresis=5: the only board with the temperature programmed. */
	.thermal      = 0x7800,
	.tempdelta    = 0x5500,
	.tssifloor5g  = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.pa5ga = {
		{ 0xff1f, 0x1763, 0xfd10, 0xff30, 0x184d, 0xfd03,
		  0xff26, 0x1773, 0xfd19, 0xff29, 0x1862, 0xfcfd },
		{ 0xff3f, 0x1927, 0xfd01, 0xff2b, 0x181a, 0xfd0d,
		  0xff2f, 0x1824, 0xfd13, 0xff2f, 0x183a, 0xfd05 },
		{ 0xff42, 0x18cf, 0xfd0e, 0xff33, 0x180a, 0xfd12,
		  0xff2a, 0x17c8, 0xfd15, 0xff2a, 0x17be, 0xfd17 },
	},
	.rxgains_5gl_elnagain = { 3, 3, 3 },
	.rxgains_5gl_triso    = { 6, 6, 6 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/* RETVAL di cold01-ch36-bw20: E #893, F #895, G post-apply #1037. */
	.rccal_e = 0x0ac3, .rccal_f = 0x0ba5,
	.rccal_g = 0x01c9,  /* -> dacbuf_cap 0xe */
	.maxp5ga = {
		{ 90, 88, 92, 88 },
		{ 90, 88, 92, 88 },
		{ 90, 88, 92, 88 },
		},
	/* agbg0=0, aga0=68. Here aga2=67 differs from aga0/aga1: which of the
	 * three wl reads has not been checked. */
	.antgain_raw = { 0, 68 },
	.pdoffset40ma = { 0x5444, 0x5444, 0x5344 },
	.pdoffset80ma = { 0x2111, 0x0111, 0x2011 },
	.mcsbw5g_po = {
		/* mcsbw{20,40,80}5g{l,m,h}po, in decimal in the NVRAM. */
		{ 0x77542222, 0x97542211, 0x98542222 },
		{ 0x66432000, 0x86531000, 0x76532222 },
		{ 0x99752200, 0x98653112, 0x97543333 },
	},
};

/*
 * archer-t5e: BCM4360 PCIe card (chip 0x4352 rev 3), hybrid wl 6.30.223, the
 * only dual-band SROM of the collection. Every field is decoded from
 * router-data/archer-t5e/srom.txt with the rev 11 offsets of bcma/bcma-next/sprom.c;
 * rccal and MAC_HW_CAP are the reads of its mmiotrace. femctrl is 1, not 6,
 * with femctrl_sub 0.
 * tssifloor5g is not decoded and takes the routers' value.
 */
static const struct board_profile PROFILE_ARCHER = {
	/* boardflags, boardflags2, boardflags3 (SROM). */
	.boardflags = 0x10001000, .boardflags2 = 0x2, .boardflags3 = 0x0,
	.name = "archer", .chip_id = 0x4352, .radio_rev = 4,
	.ucode = 832,
	/* archer-t5e/mmiotrace.zip #91-#94. */
	.cc_caps = 0x58680001, .cc_capext = 0x00000003,
	.cc_chipstatus = 0x00001a6d, .pmu_caps = 0x10a22b11,
	.chip_rev = 0x3, .pci_device = 0x43a0,
	.macaddr = { 0xc0, 0x25, 0xe9, 0x29, 0x03, 0xcd },
	.core_rev = 42, .mac_hw_cap = 0xb0518c05,
	.fem_cfg1 = 0x0851, .fem_cfg2 = 0x0051,
	.thermal = 0xffff, .tempdelta = 0xffff,
	.tssifloor5g = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.radio_ver = 0x2069, .phy_rev = 1,
	.ledbh = { [0] = 0xff, [1] = 0xff, [2] = 0xff, [3] = 0xff,
		   [4 ... 15] = 0xff },
	.num_cores = 3, .coremask = 0x7, .rxchain = 7,
	.subband5gver = 0x4,
	.pa5ga = {
		{ 0xff3f, 0x1a5c, 0xfcd0, 0xff42, 0x1a7e, 0xfcd7,
		  0xff42, 0x1913, 0xfd00, 0xff48, 0x17ee, 0xfd1b },
		{ 0xff41, 0x1a47, 0xfcd4, 0xff45, 0x1a93, 0xfcd5,
		  0xff3e, 0x1984, 0xfced, 0xff45, 0x18a3, 0xfd08 },
		{ 0xff49, 0x198b, 0xfcf2, 0xff49, 0x1943, 0xfcf8,
		  0xff3c, 0x188f, 0xfcfb, 0xff41, 0x1831, 0xfd10 },
	},
	.maxp5ga = {
		{ 80, 80, 80, 80 },
		{ 80, 80, 80, 82 },
		{ 80, 80, 80, 80 },
	},
	.rxgains_5gl_elnagain = { 3, 3, 3 },
	.rxgains_5gl_triso    = { 9, 9, 9 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/* /tmp/srom/archer.vars: maxp2ga0..2 = 80, every 2.4 GHz offset 0. */
	.maxp2ga = { 80, 80, 80 },
	.pa2ga = {
		{ 0xff37, 0x1b77, 0xfcb0 },
		{ 0xff36, 0x1b2e, 0xfcb6 },
		{ 0xff21, 0x18ec, 0xfcee },
	},
	.rxgains_2g_elnagain = { 4, 4, 4 },
	.rxgains_2g_triso    = { 9, 9, 9 },
	.rxgains_2g_trelnabyp = { 1, 1, 1 },
	.rccal_e = 0x0aba, .rccal_f = 0x0b9d,
	.rccal_g = 0x01c9,
	.antgain_raw = { 0, 0 },
	/* pdoffset40ma/80ma and every mcsbw*po word are zero in this SROM;
	 * word 100 is 0xffff: pdoffset2g40ma valid, offsets unused. */
	.pdoffset2g40ma = { 15, 15, 15 }, .pdoffset2g40mvalid = 1,
};

/*
 * MacBookAir6,1: BCM4360 (chip 0x4360 rev 3), 2x2 dual-band, hybrid wl
 * 6.30.223. Every SROM field is decoded from router-data/macbookair6-1/
 * srom-raw.txt with the rev 11 offsets of bcma/bcma-next/sprom.c; core 2
 * is unprogrammed there (0xffff, 0xff) and is carried as bcma extracts it.
 * rccal and MAC_HW_CAP are the reads of wl-firstload-20260926-190438.
 * femctrl is 2: the FEM control table stops with its warning here too.
 * The hybrid wl has no NVRAM, so ledbh4..15 are absent.
 */
static const struct board_profile PROFILE_MACBOOK = {
	/* boardflags, boardflags2, boardflags3 (SROM). */
	.boardflags = 0x10401001, .boardflags2 = 0x2, .boardflags3 = 0x1,
	.name = "macbook", .chip_id = 0x4360, .radio_rev = 4,
	.ucode = 832,
	/* wl-firstload-20260926-190438 #90-#93. */
	.cc_caps = 0x58680001, .cc_capext = 0x00000003,
	.cc_chipstatus = 0x0000024d, .pmu_caps = 0x10a22b11,
	.chip_rev = 0x3, .pci_device = 0x43a0,
	.macaddr = { 0x84, 0x38, 0x35, 0x4d, 0x18, 0x6e },
	.core_rev = 42, .mac_hw_cap = 0xb0518c05,
	.fem_cfg1 = 0x1101, .fem_cfg2 = 0x0101,
	.thermal = 0x62ff, .tempdelta = 0x5128,
	.tssifloor5g = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.radio_ver = 0x2069, .phy_rev = 1,
	.ledbh = { [0 ... 15] = 0xff },
	.num_cores = 3, .coremask = 0x3, .rxchain = 3,
	.subband5gver = 0x4,
	.pa5ga = {
		{ 0xff3a, 0x15cf, 0xfd44, 0xff36, 0x16b2, 0xfd29,
		  0xff3e, 0x15f1, 0xfd45, 0xff30, 0x155b, 0xfd4d },
		{ 0xff61, 0x1820, 0xfd0c, 0xff56, 0x17a1, 0xfd0e,
		  0xff5a, 0x17cb, 0xfd0f, 0xff5a, 0x17d9, 0xfd0d },
		{ 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff,
		  0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff },
	},
	.maxp5ga = {
		{ 72, 76, 76, 76 },
		{ 72, 76, 76, 76 },
		{ 255, 255, 255, 255 },
	},
	.rxgains_5gl_elnagain = { 3, 3, 7 },
	.rxgains_5gl_triso    = { 7, 6, 15 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/*
	 * srom-raw.txt, as docs/retrace-todo.md ("2.4 GHz") decodes it: maxp2ga
	 * 80, mcsbw202gpo = mcsbw402gpo = 0xaa555000, CCK offsets 0.
	 */
	.maxp2ga = { 80, 80, 80 },
	.mcsbw2g_po = { 0xaa555000, 0xaa555000 },
	.pa2ga = {
		{ 0xff39, 0x1776, 0xfd13 },
		{ 0xff32, 0x17c1, 0xfd0d },
		{ 0xffff, 0xffff, 0xffff },
	},
	.rxgains_2g_elnagain = { 4, 3, 7 },
	.rxgains_2g_triso    = { 7, 6, 15 },
	.rxgains_2g_trelnabyp = { 1, 1, 1 },
	.rccal_e = 0x0a7e, .rccal_f = 0x0b53,
	.rccal_g = 0x01eb,
	.antgain_raw = { 6, 6 },
	.pdoffset40ma = { 0x3323, 0x3334, 0x3332 },
	.pdoffset80ma = { 0x2322, 0x1112, 0x2332 },
	/* SROM word 100 is 0xffff: valid, offsets unused. */
	.pdoffset2g40ma = { 15, 15, 15 }, .pdoffset2g40mvalid = 1,
	.rpcal = { 0x007c, 0x0079, 0x0067, 0x0052, 0x0060 },
	.mcsbw5g_po = {
		{ 0xdd666000, 0xdd666000, 0xdd666000 },
		{ 0xdd777000, 0xdd777000, 0xdd777000 },
		{ 0xdd888000, 0xdd888000, 0xdd888000 },
	},
};

/*
 * Netgear R7000: two BCM4360 3x3 on PCIe of a BCM4709, wl 7.14.164.18
 * (microcode 928), one radio per band, so one profile per radio. Values from
 * router-data/r7000/nvram-radios.txt (pci/1/1/ for eth1, pci/2/1/ for eth2):
 * the board has no SROM, and a key the NVRAM lacks is 0 as bcm47xx_sprom.c
 * reads it (0xff for the ledbh keys). rccal is the first segment's RETVALs.
 *
 * Not in any capture: the MAC addresses (removed from the NVRAM dump) and
 * MAC_HW_CAP, which this wl writes through accessors wl_diag does not hook;
 * the latter is the tg789vac's, the same chip and wl branch.
 */
static const struct board_profile PROFILE_R7000_2G = {
	.name = "r7000-2g", .chip_id = 0x4360, .radio_rev = 4,
	.chip_rev = 0x3, .pci_device = 0x43a1,
	.radio_ver = 0x2069, .phy_rev = 1,
	.core_rev = 42, .mac_hw_cap = 0x30518c05,
	.boardflags = 0x00001000, .boardflags2 = 0x00100002,
	.boardflags3 = 0x10000003,
	.ledbh = { [0 ... 15] = 0xff },
	.num_cores = 3, .coremask = 0x7, .rxchain = 7,
	.subband5gver = 0x4,
	/* femctrl=3 pdgain2g=14 tssiposslope2g=1; femctrl_sub 3 from
	 * boardflags3. No 5 GHz key. */
	.fem_cfg1 = 0x18e1, .fem_cfg2 = 0x0000,
	/* tempthresh=120, nothing else of the thermal block. */
	.thermal = 0x7800, .tempdelta = 0x0000,
	.rpcal = { 0x01ec, 0, 0, 0, 0 },
	.antgain_raw = { 0, 0 },
	.pa2ga = {
		{ 0xff32, 0x1c30, 0xfca3 },
		{ 0xff35, 0x1be3, 0xfcb0 },
		{ 0xff33, 0x1be1, 0xfcb0 },
	},
	.maxp2ga = { 106, 106, 106 },
	.mcsbw2g_po = { 0xa976a600, 0xa976a600 },
	.cckbw202gpo = 0,
	/* Valid, so the offsets stay out of table 0x21. */
	.pdoffset2g40ma = { 15, 15, 15 }, .pdoffset2g40mvalid = 1,
	.rxgains_2g_elnagain = { 3, 3, 3 },
	.rxgains_2g_triso    = { 7, 7, 7 },
	.rxgains_2g_trelnabyp = { 1, 1, 1 },
	/* cold-2g20.zip, cold01-ch1-bw20: E, F and G post-apply. */
	.rccal_e = 0x0b7c, .rccal_f = 0x0c76,
	.rccal_g = 0x0165,
};

static const struct board_profile PROFILE_R7000_5G = {
	.name = "r7000-5g", .chip_id = 0x4360, .radio_rev = 4,
	.chip_rev = 0x3, .pci_device = 0x43a2,
	.radio_ver = 0x2069, .phy_rev = 1,
	.core_rev = 42, .mac_hw_cap = 0x30518c05,
	.boardflags = 0x30000000, .boardflags2 = 0x00300002,
	.boardflags3 = 0x10000000,
	.ledbh = { [0 ... 15] = 0xff },
	.num_cores = 3, .coremask = 0x7, .rxchain = 7,
	.subband5gver = 0x4,
	/* femctrl=3, femctrl_sub 0; pdgain5g=4 tssiposslope5g=1. No 2.4 GHz
	 * key. */
	.fem_cfg1 = 0x1800, .fem_cfg2 = 0x0041,
	/* tempthresh=120 tempoffset=255; phycal_tempdelta=255
	 * temps_period=15 temps_hysteresis=15. */
	.thermal = 0x78ff, .tempdelta = 0xffff,
	.tssifloor5g = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	.rpcal = { 0, 0x7901, 0x7cfb, 0x79fa, 0x8907 },
	.pa5ga = {
		{ 0xff4c, 0x1808, 0xfd1b, 0xff4c, 0x18cf, 0xfd0c,
		  0xff4a, 0x1920, 0xfd08, 0xff4c, 0x1949, 0xfcf6 },
		{ 0xff4a, 0x18ac, 0xfd0b, 0xff44, 0x1904, 0xfcff,
		  0xff56, 0x1a09, 0xfcfc, 0xff4f, 0x19ab, 0xfcef },
		{ 0xff4c, 0x1896, 0xfd11, 0xff43, 0x192d, 0xfcf5,
		  0xff50, 0x19ee, 0xfcf1, 0xff52, 0x19c6, 0xfcf1 },
	},
	.maxp5ga = {
		{ 106, 106, 106, 106 },
		{ 106, 106, 106, 106 },
		{ 106, 106, 106, 106 },
	},
	.antgain_raw = { 0, 0 },
	.pdoffset40ma = { 0x1111, 0x1111, 0x1111 },
	.pdoffset80ma = { 0, 0, 0 },
	/* mcsbw{20,40,80}5g{l,m,h}po: one word for every band and width. */
	.mcsbw5g_po = {
		{ 0xba768600, 0xba768600, 0xba768600 },
		{ 0xba768600, 0xba768600, 0xba768600 },
		{ 0xba768600, 0xba768600, 0xba768600 },
	},
	.rxgains_5gl_elnagain = { 4, 4, 4 },
	.rxgains_5gl_triso    = { 7, 6, 5 },
	.rxgains_5gh_elnagain = { 3, 3, 4 },
	.rxgains_5gh_triso    = { 5, 4, 4 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	/* cold-5g20.zip, cold01-ch36-bw20: E, F and G post-apply. */
	.rccal_e = 0x0b18, .rccal_f = 0x0c04,
	.rccal_g = 0x01a8,
};

/*
 * The R6400 v1's 2.4 GHz radio, `wl revinfo`: BCM4331 rev 2, corerev 29, an
 * HT-PHY rev 1 with the radio 2059 rev 0, behind a PCIe core of the first
 * generation; its SROM is in the router's NVRAM under pci/1/1/.
 */
static const struct board_profile PROFILE_R6400V1 = {
	.name = "r6400v1", .chip_id = 0x4331, .chip_rev = 0x2,
	.pci_device = 0x4332, .radio_ver = 0x2059, .radio_rev = 0,
	.phy_rev = 1, .core_rev = 29, .phy_type = 0x07,
	.host_core = 0x820, .nvram_prefix = "pci/1/1/",
};

/*
 * The Compaq CQ57's BCM4313, `wl revinfo`: chip rev 1, corerev 24, an LCN-PHY
 * rev 1 with the radio 2064 rev 1, behind a PCIe core of the first
 * generation; a station. bcma reads its SROM (rev 8) off the chip.
 */
static const struct board_profile PROFILE_CQ57 = {
	.name = "cq57", .chip_id = 0x4313, .chip_rev = 0x1,
	.pci_device = 0x4727, .radio_ver = 0x2064, .radio_rev = 1,
	.phy_rev = 1, .core_rev = 24, .phy_type = 0x08,
	.host_core = 0x820, .sta = true, .srom = true,
};

/*
 * The HP 2230's BCM43142, `wl revinfo`: chip rev 1, corerev 33, an LCN40-PHY
 * rev 3 with the radio 2065 rev 0, behind a PCIe core of the first
 * generation; a station. bcma reads its SROM (rev 10) off the chip.
 */
static const struct board_profile PROFILE_HP2230 = {
	.name = "hp2230", .chip_id = 0xa886, .chip_rev = 0x1,
	.pci_device = 0x4365, .radio_ver = 0x2065, .radio_rev = 0,
	.phy_rev = 3, .core_rev = 33, .phy_type = 0x0a,
	.host_core = 0x820, .sta = true, .srom = true,
};

/*
 * BCM43602 as found in the MacBook Pro 2015. macOS wrote the IDs below into
 * revinfo.txt of bcm43602-rev1/macbook-pro-2015 (b43-next-traces) while it
 * attached the card. They are PCI device 0x43ba, chip 0xaa52 rev 1, core
 * rev 49, PHY rev 18 and radio 2069 rev 7.
 *
 * The SROM is rev 12. The SROM values below are the words of srom.txt of the
 * same directory, at the offsets that the extractor of bcma-next/sprom.c reads.
 * srom.txt holds words 0-255 (bytes 0x000-0x1ff). The per-chain power blocks and
 * the power detector offsets are in words 256-492. macOS reads those too, and
 * vfio-boot of vfio-sta-2g6-20 has them as CC.RD, with word n at
 * off=0x0800 + 2 * n. The MAC words of srom.txt are masked, so macaddr stays at
 * zero.
 */
static const struct board_profile PROFILE_BCM43602 = {
	.name = "bcm43602", .chip_id = 0xaa52, .chip_rev = 0x1,
	.pci_device = 0x43ba, .radio_ver = 0x2069, .radio_rev = 7,
	.phy_rev = 18, .core_rev = 49,
	/*
	 * txchain=0x7 and rxchain=0x7 (srom.txt). phy_type 0 selects the AC-PHY
	 * type and host_core 0 a PCIe2 host core: the boot phase reads core
	 * 0x83c from the EROM.
	 */
	.num_cores = 3, .coremask = 0x7, .rxchain = 7,
	/* ledbh0-3=0xff (srom.txt), so b43 uses its defaults */
	.ledbh = { [0 ... 15] = 0xff },
	/* boardflags, boardflags2, boardflags3 (srom.txt) */
	.boardflags = 0x10401001, .boardflags2 = 0x2,
	.boardflags3 = 0x04000004,
	/* subband5gver=0x5 (srom.txt) */
	.subband5gver = 0x5,
	/*
	 * The two FEM words of srom.txt. femctrl=2,
	 * pdgain2g=24, tssiposslope2g=1 and pdgain5g=24, tssiposslope5g=1.
	 */
	.fem_cfg1 = 0x1181, .fem_cfg2 = 0x0181,
	/*
	 * tempthresh=0x78 tempoffset=0xff, phycal_tempdelta=0x28
	 * temps_period=0x1 temps_hysteresis=0x5 (srom.txt)
	 */
	.thermal = 0x78ff, .tempdelta = 0x5128,
	/* tssifloor5g=0x3ff x4, not programmed (srom.txt) */
	.tssifloor5g = { 0x3ff, 0x3ff, 0x3ff, 0x3ff },
	/* agbg0=0x85 and aga0=0x47 (srom.txt) */
	.antgain_raw = { 0x85, 0x47 },
	/* pdoffset40ma0-2 and pdoffset80ma0-2 (srom.txt) */
	.pdoffset40ma = { 0xffff, 0xffff, 0xffff },
	.pdoffset80ma = { 0xffff, 0xffff, 0xffff },
	/* pdoffset2g40ma0-2=0xf, pdoffset2g40mvalid=1 (srom.txt) */
	.pdoffset2g40ma = { 15, 15, 15 }, .pdoffset2g40mvalid = 1,
	/* rpcal2g and rpcal5gb0-3 (srom.txt) */
	.rpcal = { 0x08fa, 0x2f10, 0x3c11, 0x3c13, 0x4a1d },
	/* mcsbw202gpo, mcsbw402gpo, cckbw202gpo=0 (srom.txt) */
	.mcsbw2g_po = { 0x76544000, 0x76544000 },
	.cckbw202gpo = 0,
	/* SROM word 472, CC.RD off=0x0bb0 in vfio-boot */
	.pdoffsetcck = 0x1d07,
	/* SROM words 473-477, 478-482 and 488-492 */
	.pdoffset20in40m5g = { 0x6739, 0x6739, 0x6739, 0x6739, 0x6739 },
	.pdoffset40in80m5g = { 0x0c63, 0x0c63, 0x0c63, 0x0c63, 0x0c63 },
	.pdoffset20in80m5g = { 0x6b5a, 0x6b5a, 0x6b5a, 0x6b5a, 0x6b5a },
	/*
	 * SROM words 256-260, 328-332 and 400-404: CC.RD off=0x0a00-0x0a08,
	 * 0x0a90-0x0a98 and 0x0b20-0x0b28 in vfio-boot
	 */
	.maxp2ga = { 80, 80, 80 },
	.pa2ga_r12 = {
		{ 0x1c1f, 0xbef2, 0x0000, 0x0ba7 },
		{ 0x1bbe, 0xbec6, 0x0000, 0x0000 },
		{ 0x1c5c, 0xbe32, 0x0000, 0x0af2 },
	},
	/* SROM words 262-263 and 264-283, and the same of the other two chains */
	.maxp5ga = { { 72, 72, 72, 72 }, { 72, 72, 72, 72 }, { 72, 72, 72, 72 } },
	.pa5ga_r12 = {
		{ 0x1b04, 0xc3bb, 0xfe1a, 0x0000, 0x1af7, 0xc324, 0xfe74, 0x0000,
		  0x1b39, 0xc23c, 0xff2b, 0x0000, 0x1bda, 0xc198, 0xff9d, 0x0000,
		  0x1b8c, 0xc2ad, 0xff24, 0x0000 },
		{ 0x1b1e, 0xc2d0, 0xff08, 0x0000, 0x1b1a, 0xc27f, 0xff42, 0x0000,
		  0x1b84, 0xc208, 0xffdd, 0x0000, 0x1b6f, 0xc255, 0xffcd, 0x0000,
		  0x1bda, 0xc214, 0x0000, 0x0000 },
		{ 0x1b1e, 0xc1ba, 0xff54, 0x0000, 0x1b6e, 0xc18c, 0xff76, 0x0000,
		  0x1b51, 0xc204, 0xff7f, 0x0000, 0x1b79, 0xc1ed, 0xffa1, 0x0000,
		  0x1bc2, 0xc17b, 0xffe0, 0x0000 },
	},
	/* SROM words 288-307, and the same of the other two chains */
	.pa5ga_r12_bw40 = {
		{ 0x1b7b, 0xd218, 0xf58a, 0x0000, 0x1b98, 0xd17b, 0xf5e4, 0x0000,
		  0x1bfb, 0xcfee, 0xf6d2, 0x0000, 0x1c01, 0xd08d, 0xf6c3, 0x0000,
		  0x1bf7, 0xd26a, 0xf5ff, 0x0000 },
		{ 0x1be2, 0xd1ab, 0xf630, 0x0000, 0x1bf7, 0xd095, 0xf6ce, 0x0000,
		  0x1c10, 0xd071, 0xf735, 0x0000, 0x1ca1, 0xd066, 0xf746, 0x0000,
		  0x1cb4, 0xd0e2, 0xf711, 0x0000 },
		{ 0x1b66, 0xd163, 0xf602, 0x0000, 0x1b98, 0xd020, 0xf6ac, 0x0000,
		  0x1c0f, 0xd04b, 0xf6da, 0x0000, 0x1c25, 0xd07b, 0xf6db, 0x0000,
		  0x1c28, 0xd232, 0xf623, 0x0000 },
	},
	/* SROM words 308-327, and the same of the other two chains */
	.pa5ga_r12_bw80 = {
		{ 0x1ae9, 0xcddb, 0xf8a0, 0x0000, 0x1afd, 0xcdf8, 0xf883, 0x0000,
		  0x1b45, 0xccdc, 0xf956, 0x0000, 0x1b44, 0xcea2, 0xf8c3, 0x0000,
		  0x1b95, 0xcd47, 0xf95e, 0x0000 },
		{ 0x1b3a, 0xcd0b, 0xf97e, 0x0000, 0x1b35, 0xcc7d, 0xf9e5, 0x0000,
		  0x1ba2, 0xccdb, 0xf9e0, 0x0000, 0x1bd1, 0xcd75, 0xf9b0, 0x0000,
		  0x1be3, 0xcde6, 0xf977, 0x0000 },
		{ 0x1b16, 0xcd7d, 0xf8f5, 0x0000, 0x1b07, 0xce18, 0xf8c8, 0x0000,
		  0x1b50, 0xcd30, 0xf963, 0x0000, 0x1b72, 0xce09, 0xf931, 0x0000,
		  0x1ba0, 0xcd76, 0xf969, 0x0000 },
	},
	/* mcsbw{20,40,80}5g{l,m,h}po (srom.txt) */
	.mcsbw5g_po = {
		{ 0x97644000, 0x97644000, 0x97644000 },
		{ 0x97644000, 0x97644000, 0x97644000 },
		{ 0xa8644000, 0xa8644000, 0xa8644000 },
	},
	/*
	 * SROM words 261, 333 and 405, 0xb2bb on the three chains. The low byte
	 * is 2.4 GHz and the high byte is 5 GHz, each with trelnabyp in bit 7,
	 * triso in bits 6:3 and elnagain in bits 2:0. Words 483-485, the gains
	 * of the middle and upper 5 GHz channels, are 0xffff on this card.
	 */
	.rxgains_5gl_elnagain = { 2, 2, 2 },
	.rxgains_5gl_triso    = { 6, 6, 6 },
	.rxgains_5gh_elnagain = { 7, 7, 7 },
	.rxgains_5gh_triso    = { 15, 15, 15 },
	.rxgains_5gh_trelnabyp = { 1, 1, 1 },
	.rxgains_2g_elnagain = { 3, 3, 3 },
	.rxgains_2g_triso    = { 7, 7, 7 },
	.rxgains_2g_trelnabyp = { 1, 1, 1 },
	.srom = true,
};

/* One-shot mock storage. Lives for the whole run. */
/* The profile by name, as the two suites pass it (argv or B43_BOARD). */
static inline const struct board_profile *board_profile_lookup(const char *name)
{
	if (name && !strcmp(name, "agcombo"))
		return &PROFILE_AGCOMBO;
	if (name && !strcmp(name, "dsl"))
		return &PROFILE_DSL;
	if (name && !strcmp(name, "tg789"))
		return &PROFILE_TG789;
	if (name && !strcmp(name, "archer"))
		return &PROFILE_ARCHER;
	if (name && !strcmp(name, "macbook"))
		return &PROFILE_MACBOOK;
	if (name && !strcmp(name, "r7000-2g"))
		return &PROFILE_R7000_2G;
	if (name && !strcmp(name, "r7000-5g"))
		return &PROFILE_R7000_5G;
	if (name && !strcmp(name, "r6400v1"))
		return &PROFILE_R6400V1;
	if (name && !strcmp(name, "cq57"))
		return &PROFILE_CQ57;
	if (name && !strcmp(name, "hp2230"))
		return &PROFILE_HP2230;
	if (name && !strcmp(name, "bcm43602"))
		return &PROFILE_BCM43602;
	return &PROFILE_D6220;
}

/*
 * Profile -> SROM, with the same masks bcmn_sprom_extract_r11() uses
 * (SROM11_FEM_CFG1/2, offsets 0x0AA/0x0AC). The profile stands in for bcma:
 * on the hardware the per-rate fields are filled by bcma/bcma-next/sprom.c's
 * bcmn_sprom_extract_r11(), from words 176/178/180 and the two blocks after
 * them at stride 8.
 */
static inline void board_profile_to_sprom(const struct board_profile *p,
					  struct ssbn_sprom *s)
{
	u16 c1 = p->fem_cfg1, c2 = p->fem_cfg2;
	unsigned int c, b, w;

	memset(s, 0, sizeof(*s));
	/* The 802.11 core's address, which bcma takes from the same NVRAM
	 * key: b43 registers it as the permanent address. */
	memcpy(s->il0mac, p->macaddr, sizeof(s->il0mac));
	s->boardflags_lo = p->boardflags & 0xffff;
	s->boardflags_hi = p->boardflags >> 16;
	s->boardflags2_lo = p->boardflags2 & 0xffff;
	s->boardflags2_hi = p->boardflags2 >> 16;
	s->boardflags3 = p->boardflags3;
	s->rxchain = p->rxchain;
	s->txchain = p->rxchain;
	s->subband5gver = p->subband5gver;
	for (b = 0; b < 2; b++)
		s->antenna_gain_qdb[b] = (s8)(4 * (p->antgain_raw[b] & 0x3f) +
					      (p->antgain_raw[b] >> 6));
	memcpy(s->pdoffset40ma, p->pdoffset40ma, sizeof(s->pdoffset40ma));
	memcpy(s->pdoffset80ma, p->pdoffset80ma, sizeof(s->pdoffset80ma));
	memcpy(s->pdoffset2g40ma, p->pdoffset2g40ma, sizeof(s->pdoffset2g40ma));
	s->pdoffset2g40mvalid = p->pdoffset2g40mvalid;
	s->pdoffsetcck = p->pdoffsetcck;
	memcpy(s->pdoffset20in40m5g, p->pdoffset20in40m5g,
	       sizeof(s->pdoffset20in40m5g));
	memcpy(s->pdoffset40in80m5g, p->pdoffset40in80m5g,
	       sizeof(s->pdoffset40in80m5g));
	memcpy(s->pdoffset20in80m5g, p->pdoffset20in80m5g,
	       sizeof(s->pdoffset20in80m5g));
	s->rpcal2g = p->rpcal[0];
	memcpy(s->rpcal5gb, &p->rpcal[1], sizeof(s->rpcal5gb));

	s->tssiposslope2g = c1 & 0x0001;
	s->epagain2g      = (c1 & 0x000e) >> 1;
	s->pdgain2g       = (c1 & 0x01f0) >> 4;
	s->tworangetssi2g = (c1 & 0x0200) >> 9;
	s->papdcap2g      = (c1 & 0x0400) >> 10;
	s->femctrl        = (c1 & 0xf800) >> 11;
	s->tssiposslope5g = c2 & 0x0001;
	s->epagain5g      = (c2 & 0x000e) >> 1;
	s->pdgain5g       = (c2 & 0x01f0) >> 4;
	s->tworangetssi5g = (c2 & 0x0200) >> 9;
	s->papdcap5g      = (c2 & 0x0400) >> 10;
	s->gainctrlsph    = (c2 & 0xf800) >> 11;

	s->tempthresh       = p->thermal >> 8;
	s->tempoffset       = p->thermal & 0xff;
	s->phycal_tempdelta = p->tempdelta & 0xff;
	s->temps_period     = (p->tempdelta >> 8) & 0xf;
	s->temps_hysteresis = p->tempdelta >> 12;

	memcpy(s->tssifloor5g, p->tssifloor5g, sizeof(s->tssifloor5g));
	s->gpio0 = p->ledbh[0];
	s->gpio1 = p->ledbh[1];
	s->gpio2 = p->ledbh[2];
	s->gpio3 = p->ledbh[3];
	memcpy(s->gpio_ext, &p->ledbh[4], sizeof(s->gpio_ext));
	memcpy(s->rxgains_5gl.elnagain, p->rxgains_5gl_elnagain,
	       sizeof(s->rxgains_5gl.elnagain));
	memcpy(s->rxgains_5gl.triso, p->rxgains_5gl_triso,
	       sizeof(s->rxgains_5gl.triso));
	memcpy(s->rxgains_5gh.elnagain, p->rxgains_5gh_elnagain,
	       sizeof(s->rxgains_5gh.elnagain));
	memcpy(s->rxgains_5gh.triso, p->rxgains_5gh_triso,
	       sizeof(s->rxgains_5gh.triso));
	memcpy(s->rxgains_5gh.trelnabyp, p->rxgains_5gh_trelnabyp,
	       sizeof(s->rxgains_5gh.trelnabyp));
	memcpy(s->rxgains_2g.elnagain, p->rxgains_2g_elnagain,
	       sizeof(s->rxgains_2g.elnagain));
	memcpy(s->rxgains_2g.triso, p->rxgains_2g_triso,
	       sizeof(s->rxgains_2g.triso));
	memcpy(s->rxgains_2g.trelnabyp, p->rxgains_2g_trelnabyp,
	       sizeof(s->rxgains_2g.trelnabyp));

	for (c = 0; c < 3; c++) {
		memcpy(s->core_pwr_info[c].pa5ga, p->pa5ga[c],
		       sizeof(s->core_pwr_info[c].pa5ga));
		memcpy(s->core_pwr_info[c].maxp5ga, p->maxp5ga[c],
		       sizeof(s->core_pwr_info[c].maxp5ga));
		memcpy(s->core_pwr_info[c].pa2ga, p->pa2ga[c],
		       sizeof(s->core_pwr_info[c].pa2ga));
		memcpy(s->core_pwr_info[c].pa2ga_r12, p->pa2ga_r12[c],
		       sizeof(s->core_pwr_info[c].pa2ga_r12));
		memcpy(s->core_pwr_info[c].pa5ga_r12, p->pa5ga_r12[c],
		       sizeof(s->core_pwr_info[c].pa5ga_r12));
		memcpy(s->core_pwr_info[c].pa5ga_r12_bw40, p->pa5ga_r12_bw40[c],
		       sizeof(s->core_pwr_info[c].pa5ga_r12_bw40));
		memcpy(s->core_pwr_info[c].pa5ga_r12_bw80, p->pa5ga_r12_bw80[c],
		       sizeof(s->core_pwr_info[c].pa5ga_r12_bw80));
		s->core_pwr_info[c].maxp2ga = p->maxp2ga[c];
	}
	s->mcsbw202gpo = p->mcsbw2g_po[0];
	s->mcsbw402gpo = p->mcsbw2g_po[1];
	s->cckbw202gpo = p->cckbw202gpo;

	for (b = 0; b < 3; b++) {
		u32 *dst[3][3] = {
			{ &s->mcsbw205glpo, &s->mcsbw405glpo, &s->mcsbw805glpo },
			{ &s->mcsbw205gmpo, &s->mcsbw405gmpo, &s->mcsbw805gmpo },
			{ &s->mcsbw205ghpo, &s->mcsbw405ghpo, &s->mcsbw805ghpo },
		};

		for (w = 0; w < 3; w++)
			*dst[b][w] = p->mcsbw5g_po[b][w];
	}
}

#endif /* B43_TEST_BOARD_PROFILE_H_ */
