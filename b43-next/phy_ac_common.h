/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B43_PHY_AC_COMMON_H_
#define B43_PHY_AC_COMMON_H_

/*
 * What phy_ac.c shares with the file of one PHY revision (phy_ac_rev18.c). The
 * definitions have the comments.
 */

#include "phy_ac.h"

struct b43_phy_ac_channeltab_e_radio2069;

/* Bits of boardflags3: the FEM sub-type, and AvVmid comes from the board. */
#define B43_BFL3_FEMCTRL_SUB	0x00000007
#define B43_BFL3_AVVIM		0x40000000

/*
 * The two AFE power banks. OFF is the 0x173e..0x1720 bank with 0x1721=0xffff,
 * 0x1725=0x1fff and 0x1720=0x03ff, every AFE block powered down: it closes
 * every `wl down` and opens the attach, twice. ON is the four-write bank
 * with 0x1721=0x5000 and 0x1720=0x0180: the front end powering up for the
 * channel switch.
 */
enum b43_phy_ac_afe_mode {
	B43_PHY_AC_AFE_ON,	/* front-end powered, ready for the switch */
	B43_PHY_AC_AFE_OFF,	/* front-end powered down: attach and wl down */
};

enum b43_phy_ac_chain_site {
	B43_PHY_AC_CHAIN_SETUP,		/* channel setup (x2) and down */
	B43_PHY_AC_CHAIN_TXPWR,		/* b43_phy_ac_txpwr_adjust() */
};

struct b43_phy_ac_farrow_mode {
	u16 div;		/* D in the ratio */
	u16 mul;		/* M in the ratio and the deltaphase */
	u64 dphase_num;		/* K in the deltaphase */
	u16 mu;			/* 0x0199 / 0x01a0, bits 6:0 */
	u16 cfg;		/* 0x019c / 0x01a3 */
};

extern const u16 b43_phy_ac_adc_hi[8];
extern const u16 b43_phy_ac_adc_lo[8];
extern const u16 b43_phy_ac_crs_regs[8];
extern const u8 b43_phy_ac_crs_ladder[3][15];
extern const u16 b43_phy_ac_rxlpf_lo_cell[3][3];
extern const struct b43_phy_ac_farrow_mode b43_phy_ac_farrow_mode_20_40;
extern const struct b43_phy_ac_farrow_mode b43_phy_ac_farrow_mode_80;
extern const struct b43_phy_ac_farrow_mode b43_phy_ac_farrow_mode_2g_20;

void b43_phy_ac_chipctl_set(struct b43_wldev *dev, u32 bits);
unsigned int b43_phy_ac_pa5g_group(struct b43_wldev *dev, u16 freq);
void b43_radio_2069_channel_setup(struct b43_wldev *dev,
				  const struct b43_phy_ac_channeltab_e_radio2069 *e);
void b43_radio_2069_rccal(struct b43_wldev *dev);
void b43_radio_2069_afecal(struct b43_wldev *dev);
void b43_radio_2069_pwron(struct b43_wldev *dev);
void b43_phy_ac_wd_head_words(struct b43_wldev *dev, bool entry);
void b43_phy_ac_shm_readback_block(struct b43_wldev *dev);
void b43_phy_ac_basic_rate_map(struct b43_wldev *dev);
void b43_phy_ac_chainmask_block(struct b43_wldev *dev,
				enum b43_phy_ac_chain_site site);
void b43_phy_ac_prb_rsp_rate_po(struct b43_wldev *dev,
				enum b43_phy_ac_chain_site site);
void b43_phy_ac_shm_mac_config_block(struct b43_wldev *dev);
unsigned int b43_phy_ac_idle_tssi_passes(struct b43_wldev *dev);
bool b43_phy_ac_rfseq_wait_done(struct b43_wldev *dev, u16 busy,
				unsigned int turns);
bool b43_phy_ac_txpwr_recalc(struct b43_wldev *dev);
void b43_phy_ac_txpwr_target_write(struct b43_wldev *dev);
void b43_phy_ac_bss_cc_update(struct b43_wldev *dev,
			      enum b43_phy_ac_chain_site site);
u16 b43_phy_ac_beacon_phyctl1(struct b43_wldev *dev,
			      enum b43_phy_ac_chain_site site);
void b43_phy_ac_pwr_report(struct b43_wldev *dev);
void b43_phy_ac_est_pwr_lut(struct b43_wldev *dev, unsigned int core,
			    unsigned int grp, u16 *lut);
void b43_phy_ac_rxcore_setstate(struct b43_wldev *dev, u8 coremask);
void b43_phy_ac_fem_040a_set(struct b43_wldev *dev);
void b43_phy_ac_set_analog_tx_lpf_locked(struct b43_wldev *dev,
					 u16 stages,
					 int f0, int f6, int f3,
					 int f9, int f17,
					 u32 only_core);
void b43_phy_ac_set_analog_tx_lpf(struct b43_wldev *dev, u16 stages,
				  int f0, int f6, int f3, int f9,
				  int f17, u32 only_core);
enum nl80211_chan_width
b43_phy_ac_width(const struct cfg80211_chan_def *chandef);
u16 b43_phy_ac_chanspec(const struct cfg80211_chan_def *chandef);
void b43_phy_ac_radio_percore_setup_1(struct b43_wldev *dev);
void b43_phy_ac_coeff_bank_lut(struct b43_wldev *dev);
void b43_phy_ac_coeff_bank_0312(struct b43_wldev *dev);
void b43_phy_ac_coeff_bank_cores(struct b43_wldev *dev);
u16 b43_phy_ac_avvmid_cell(struct b43_wldev *dev, unsigned int core,
			   bool band2g, unsigned int grp);
void b43_phy_ac_rx_evm_shaping_override(struct b43_wldev *dev);
const struct ssbn_sprom_rxgains *
b43_phy_ac_rxgains(struct b43_wldev *dev, unsigned int core);
u16 b43_phy_ac_agc_ee(struct b43_wldev *dev, unsigned int core);

/* The RX gain settings of a core, as the registers take them. */
struct b43_phy_ac_agc_regs {
	u16 w[10];		/* 0x06dc to 0x06e5 */
	u16 tbl;		/* the first setting (w[0], w[1]), in table 7 */
	bool move;		/* the biq0-to-biq1 step on 0x06dd, if it has one */
};

void b43_phy_ac_agc_regs_get(struct b43_wldev *dev, unsigned int core,
			     struct b43_phy_ac_agc_regs *r);
void b43_phy_ac_agc_regs_write(struct b43_wldev *dev, unsigned int core,
			       const struct b43_phy_ac_agc_regs *r);
void b43_phy_ac_post_noise_shaping_rx_regprog(struct b43_wldev *dev);
/* One cell of the gain curve, see b43_phy_ac_read_gaincurve(). */
struct b43_phy_ac_gaincurve {
	u8 bbmult;
	u16 coeff[3];
};
void b43_phy_ac_read_gaincurve(struct b43_wldev *dev, u16 offset,
			       struct b43_phy_ac_gaincurve *gc);
void b43_phy_ac_force_clock(struct b43_wldev *dev, bool force);
void b43_phy_ac_adc_hold(struct b43_wldev *dev, bool hold);
void b43_phy_ac_clip_det(struct b43_wldev *dev, bool enable);
void b43_phy_ac_classctl_write(struct b43_wldev *dev, bool arm);
void b43_phy_ac_radar_arm(struct b43_wldev *dev, bool on);
void b43_phy_ac_crs_note_channel(struct b43_wldev *dev);
unsigned int b43_phy_ac_crs_index(struct b43_wldev *dev,
				  unsigned int core);
void b43_phy_ac_crs_note_prog(struct b43_wldev *dev, unsigned int idx0);
bool b43_phy_ac_crs_moved(struct b43_wldev *dev);
void b43_phy_ac_prog_bank_0910(struct b43_wldev *dev);
bool b43_phy_ac_may_calibrate_tx(struct b43_wldev *dev);
void b43_phy_ac_bss_up(struct b43_wldev *dev);
void b43_phy_ac_tempsense(struct b43_wldev *dev);
bool b43_phy_ac_cal_reads_temp(struct b43_wldev *dev);
void b43_phy_ac_probe_cores(struct b43_wldev *dev);
void b43_phy_ac_mhf_bringup_clears(struct b43_wldev *dev);
void b43_phy_ac_enable_afe(struct b43_wldev *dev,
			   enum b43_phy_ac_afe_mode mode);
void b43_phy_ac_afe_arm(struct b43_wldev *dev,
			enum b43_phy_ac_afe_mode mode,
			u16 v417, u16 v416);
void b43_phy_ac_pmu_req(struct b43_wldev *dev, bool on);
bool b43_phy_ac_cold_preamble_due(struct b43_wldev *dev);
void b43_phy_ac_attach_mac_preamble(struct b43_wldev *dev);
void b43_phy_ac_cold_mac_preamble(struct b43_wldev *dev);
void b43_phy_ac_probe_peek(struct b43_wldev *dev);
void b43_phy_ac_wd_stats_clear(struct b43_wldev *dev);
void b43_phy_ac_noise_sample_request(struct b43_wldev *dev);
bool b43_phy_ac_wd_mode_next(struct b43_wldev *dev);
void b43_phy_ac_wd_stats_poll_opt(struct b43_wldev *dev,
				  bool head_sweep,
				  unsigned int ctr32_passes);
void b43_phy_ac_wd_stats_tail(struct b43_wldev *dev);
void b43_phy_ac_wd_stats_poll(struct b43_wldev *dev);
bool b43_phy_ac_wd_body(struct b43_wldev *dev, bool tempsense,
			bool tail);
unsigned int b43_phy_ac_temps_period(struct b43_wldev *dev);
void b43_phy_ac_wd_region_dump(struct b43_wldev *dev);
bool b43_phy_ac_calibrate(struct b43_wldev *dev);
void b43_phy_ac_radar_thresh(struct b43_wldev *dev);
void b43_phy_ac_post_bringup_tail(struct b43_wldev *dev);
void b43_phy_ac_down(struct b43_wldev *dev);
u16 b43_phy_ac_seccrs_mask(u16 chanspec);
int b43_phy_ac_op_allocate(struct b43_wldev *dev);
void b43_phy_ac_op_prepare_structs(struct b43_wldev *dev);

/* phy_ac_rev18.c */
int b43_phy_ac_rev18_op_allocate(struct b43_wldev *dev);
void b43_phy_ac_rev18_op_prepare_structs(struct b43_wldev *dev);
void b43_phy_ac_rev18_idle_tssi_meas(struct b43_wldev *dev);
extern const struct b43_phy_ac_tx_limit b43_phy_ac_rev18_tx_limits[];
int b43_phy_ac_rev18_op_init(struct b43_wldev *dev);
void b43_phy_ac_rev18_op_software_rfkill(struct b43_wldev *dev, bool blocked);
void b43_phy_ac_rev18_op_switch_analog(struct b43_wldev *dev, bool on);
int b43_phy_ac_rev18_op_switch_channel(struct b43_wldev *dev, unsigned int new_channel);
void b43_phy_ac_rev18_op_adjust_txpower(struct b43_wldev *dev);
void b43_phy_ac_rev18_op_pwork_1sec(struct b43_wldev *dev);
void b43_phy_ac_rev18_op_pwork_60sec(struct b43_wldev *dev);
void b43_phy_ac_rev18_op_channel_calibrate(struct b43_wldev *dev,
					   bool cac_done);
void b43_phy_ac_rev18_watchdog(struct b43_wldev *dev);
void b43_phy_ac_rev18_noise_sample_done(struct b43_wldev *dev);

#endif /* B43_PHY_AC_COMMON_H_ */
