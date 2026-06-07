// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sony IMX708 CMOS Image Sensor Driver
 *
 * Adapted for LuckFox Pico Mini B + Raspberry Pi Camera Module V3.
 *
 * Hardware assumptions:
 *  - No external clock: camera board provides 24 MHz crystal oscillator
 *  - No reset GPIO: camera board has RC-based POR circuit
 *  - Power supply control is OPTIONAL: a stock adapter keeps the camera
 *    board LDOs enabled, but the Luckfox Pico Mini custom adapter routes the
 *    module's LDO-enable to SoC GPIO3_C5 (gpio117, 1.8 V MIPI/CSI domain).
 *    When the DT declares the "enable" GPIO the driver powers the module by
 *    asserting that line; when absent it is a no-op (see enable_gpio).
 *
 * Based on imx219.c (Raspberry Pi Trading Ltd / Dave Stevenson)
 * Core register tables derived from raspberrypi/linux imx708.c (rpi-5.15.y).
 *
 * NOTE: Undocumented sensor tuning registers (0x38xx/0x39xx range) are
 * omitted here. Source them from raspberrypi/linux imx708.c and append
 * them to imx708_common_regs[] for optimal image quality.
 *
 * Copyright (C) 2022 Raspberry Pi Ltd
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-mediabus.h>
#include <asm/unaligned.h>

/* Register widths */
#define IMX708_REG_8BIT		1
#define IMX708_REG_16BIT	2

/* Mode select */
#define IMX708_REG_MODE_SELECT	0x0100
#define IMX708_MODE_STANDBY	0x00
#define IMX708_MODE_STREAMING	0x01

/* Chip ID */
#define IMX708_REG_CHIP_ID	0x0016
#define IMX708_CHIP_ID		0x0708

/* MIPI lane configuration */
#define IMX708_REG_CSI_LANE_MODE	0x0114
#define IMX708_CSI_2_LANE_MODE		0x01

/* External clock frequency (encoded as MHz * 256; 24 MHz = 0x1800) */
#define IMX708_REG_EXCK_FREQ_H	0x012A
#define IMX708_REG_EXCK_FREQ_L	0x012B

/* Vertical / horizontal timing */
#define IMX708_REG_FRAME_LEN_H	0x0160
#define IMX708_REG_FRAME_LEN_L	0x0161
#define IMX708_REG_LINE_LEN_H	0x0162
#define IMX708_REG_LINE_LEN_L	0x0163
#define IMX708_VBLANK_MIN	4
#define IMX708_VTS_MAX		0xFFFF

/* Exposure */
#define IMX708_REG_EXPOSURE_H	0x0202
#define IMX708_REG_EXPOSURE_L	0x0203
#define IMX708_EXPOSURE_MIN	1
#define IMX708_EXPOSURE_STEP	1
#define IMX708_EXPOSURE_DEFAULT	0x0640

/* Analog gain */
#define IMX708_REG_ANA_GAIN_H	0x0204
#define IMX708_REG_ANA_GAIN_L	0x0205
#define IMX708_ANA_GAIN_MIN	0
#define IMX708_ANA_GAIN_MAX	960
#define IMX708_ANA_GAIN_STEP	1
#define IMX708_ANA_GAIN_DEFAULT	0

/* Digital gain */
#define IMX708_REG_DIG_GAIN_GLOBAL_H	0x020E
#define IMX708_REG_DIG_GAIN_GLOBAL_L	0x020F
#define IMX708_DGTL_GAIN_MIN		0x0100
#define IMX708_DGTL_GAIN_MAX		0x0FFF
#define IMX708_DGTL_GAIN_DEFAULT	0x0100
#define IMX708_DGTL_GAIN_STEP		1

/* Flip/mirror */
#define IMX708_REG_ORIENTATION		0x0172

/* Test pattern */
#define IMX708_REG_TEST_PATTERN		0x0600
#define IMX708_TEST_PATTERN_DISABLE	0

static const char * const imx708_test_pattern_menu[] = {
	"Disabled",
	"Solid Color",
	"Eight Vertical Colour Bars",
	"Colour Bars With Fade to Grey",
	"PN9",
};

/* Pixel array size (native, including optical black) */
#define IMX708_NATIVE_WIDTH		4624U
#define IMX708_NATIVE_HEIGHT		2616U

/* Active pixel array */
#define IMX708_PIXEL_ARRAY_LEFT		8U
#define IMX708_PIXEL_ARRAY_TOP		16U
#define IMX708_PIXEL_ARRAY_WIDTH	4608U
#define IMX708_PIXEL_ARRAY_HEIGHT	2592U

/*
 * Link frequency 450 MHz × 2 lanes / 10 bits-per-pixel × 2 (raw->bayer
 * effective output rate accounting for the binning factor) ≈ 590 MHz.
 * Matches IMX708_INITIAL_PIXEL_RATE used by the canonical RPi driver.
 */
#define IMX708_DEFAULT_LINK_FREQ	450000000LL
#define IMX708_PIXEL_RATE		590000000ULL

/*
 * HMAX/VMAX must match the values programmed by mode_2304x1296_regs[]
 * (registers 0x0342/0x0343 = 0x1E90 = 7824, 0x0340/0x0341 = 0x0538 = 1336).
 * VBLANK and exposure clamps in V4L2 controls are derived from these.
 */
#define IMX708_2304_1296_HMAX		7824
#define IMX708_2304_1296_VMAX		1336

struct imx708_reg {
	u16 address;
	u8  val;
};

struct imx708_reg_list {
	unsigned int num_of_regs;
	const struct imx708_reg *regs;
};

struct imx708_mode {
	unsigned int width;
	unsigned int height;
	struct v4l2_rect crop;
	unsigned int hts_def;
	unsigned int vts_def;
	const struct imx708_reg_list reg_list;
};

/* ------------------------------------------------------------------ */
/*  Register tables                                                     */
/* ------------------------------------------------------------------ */

/*
 * Sensor-wide initialisation. Most of these are undocumented tuning
 * registers (analog bias, ADC, internal PLL trim) and are required for
 * the sensor to actually emit a valid MIPI stream. Sourced verbatim
 * from raspberrypi/linux drivers/media/i2c/imx708.c (mode_common_regs).
 */
static const struct imx708_reg imx708_common_regs[] = {
	{0x0100, 0x00},
	{0x0136, 0x18},
	{0x0137, 0x00},
	{0x33F0, 0x02},
	{0x33F1, 0x05},
	{0x3062, 0x00},
	{0x3063, 0x12},
	{0x3068, 0x00},
	{0x3069, 0x12},
	{0x306A, 0x00},
	{0x306B, 0x30},
	{0x3076, 0x00},
	{0x3077, 0x30},
	{0x3078, 0x00},
	{0x3079, 0x30},
	{0x5E54, 0x0C},
	{0x6E44, 0x00},
	{0xB0B6, 0x01},
	{0xE829, 0x00},
	{0xF001, 0x08},
	{0xF003, 0x08},
	{0xF00D, 0x10},
	{0xF00F, 0x10},
	{0xF031, 0x08},
	{0xF033, 0x08},
	{0xF03D, 0x10},
	{0xF03F, 0x10},
	{0x0112, 0x0A},
	{0x0113, 0x0A},
	{0x0114, 0x01},
	{0x0B8E, 0x01},
	{0x0B8F, 0x00},
	{0x0B94, 0x01},
	{0x0B95, 0x00},
	{0x3400, 0x01},
	{0x3478, 0x01},
	{0x3479, 0x1c},
	{0x3091, 0x01},
	{0x3092, 0x00},
	{0x3419, 0x00},
	{0xBCF1, 0x02},
	{0x3094, 0x01},
	{0x3095, 0x01},
	{0x3362, 0x00},
	{0x3363, 0x00},
	{0x3364, 0x00},
	{0x3365, 0x00},
	{0x0138, 0x01},
};

/*
 * 2304 × 1296 @ ~30 fps via 2×2 pixel binning. Sourced verbatim from
 * raspberrypi/linux mode_2x2binned_regs[] plus the 450 MHz link-freq
 * trim from link_450Mhz_regs[] (0x030E/0x030F). PLL/timing/blanking
 * here override defaults; the table is self-contained for this mode.
 */
static const struct imx708_reg mode_2304x1296_regs[] = {
	{0x0342, 0x1E},
	{0x0343, 0x90},
	{0x0340, 0x05},
	{0x0341, 0x38},
	{0x0344, 0x00},
	{0x0345, 0x00},
	{0x0346, 0x00},
	{0x0347, 0x00},
	{0x0348, 0x11},
	{0x0349, 0xFF},
	{0x034A, 0x0A},
	{0x034B, 0x1F},
	{0x0220, 0x62},
	{0x0222, 0x01},
	{0x0900, 0x01},
	{0x0901, 0x22},
	{0x0902, 0x08},
	{0x3200, 0x41},
	{0x3201, 0x41},
	{0x32D5, 0x00},
	{0x32D6, 0x00},
	{0x32DB, 0x01},
	{0x32DF, 0x00},
	{0x350C, 0x00},
	{0x350D, 0x00},
	{0x0408, 0x00},
	{0x0409, 0x00},
	{0x040A, 0x00},
	{0x040B, 0x00},
	{0x040C, 0x09},
	{0x040D, 0x00},
	{0x040E, 0x05},
	{0x040F, 0x10},
	{0x034C, 0x09},
	{0x034D, 0x00},
	{0x034E, 0x05},
	{0x034F, 0x10},
	{0x0301, 0x05},
	{0x0303, 0x02},
	{0x0305, 0x02},
	{0x0306, 0x00},
	{0x0307, 0x7A},
	{0x030B, 0x02},
	{0x030D, 0x04},
	{0x0310, 0x01},
	/* Link freq 450 MHz */
	{0x030E, 0x01},
	{0x030F, 0x2C},
	{0x3CA0, 0x00},
	{0x3CA1, 0x3C},
	{0x3CA4, 0x00},
	{0x3CA5, 0x3C},
	{0x3CA6, 0x00},
	{0x3CA7, 0x00},
	{0x3CAA, 0x00},
	{0x3CAB, 0x00},
	{0x3CB8, 0x00},
	{0x3CB9, 0x1C},
	{0x3CBA, 0x00},
	{0x3CBB, 0x08},
	{0x3CBC, 0x00},
	{0x3CBD, 0x1E},
	{0x3CBE, 0x00},
	{0x3CBF, 0x0A},
	{0x0202, 0x05},
	{0x0203, 0x08},
	{0x0224, 0x01},
	{0x0225, 0xF4},
	{0x3116, 0x01},
	{0x3117, 0xF4},
	{0x0204, 0x00},
	{0x0205, 0x70},
	{0x0216, 0x00},
	{0x0217, 0x70},
	{0x0218, 0x01},
	{0x0219, 0x00},
	{0x020E, 0x01},
	{0x020F, 0x00},
	{0x3118, 0x00},
	{0x3119, 0x70},
	{0x311A, 0x01},
	{0x311B, 0x00},
	{0x341A, 0x00},
	{0x341B, 0x00},
	{0x341C, 0x00},
	{0x341D, 0x00},
	{0x341E, 0x00},
	{0x341F, 0x90},
	{0x3420, 0x00},
	{0x3421, 0x6C},
	{0x3366, 0x00},
	{0x3367, 0x00},
	{0x3368, 0x00},
	{0x3369, 0x00},
};

static const struct imx708_mode supported_modes[] = {
	{
		.width    = 2304,
		.height   = 1296,
		.crop = {
			.left   = IMX708_PIXEL_ARRAY_LEFT,
			.top    = IMX708_PIXEL_ARRAY_TOP,
			.width  = IMX708_PIXEL_ARRAY_WIDTH,
			.height = IMX708_PIXEL_ARRAY_HEIGHT,
		},
		.hts_def  = IMX708_2304_1296_HMAX,
		.vts_def  = IMX708_2304_1296_VMAX,
		.reg_list = {
			.num_of_regs = ARRAY_SIZE(mode_2304x1296_regs),
			.regs        = mode_2304x1296_regs,
		},
	},
};

/* Bayer order varies with flip bits in register 0x0172 */
static const u32 imx708_mbus_codes[] = {
	MEDIA_BUS_FMT_SRGGB10_1X10,
	MEDIA_BUS_FMT_SGRBG10_1X10,
	MEDIA_BUS_FMT_SGBRG10_1X10,
	MEDIA_BUS_FMT_SBGGR10_1X10,
};

/* ------------------------------------------------------------------ */
/*  Driver state                                                        */
/* ------------------------------------------------------------------ */

struct imx708 {
	struct v4l2_subdev        sd;
	struct media_pad          pad;
	struct v4l2_mbus_framefmt fmt;

	/*
	 * Optional camera power-enable line. On the Luckfox Pico Mini a custom
	 * adapter routes the camera module's LDO-enable (camera FPC pin 17) to
	 * GPIO3_C5 (gpio117) in the 1.8 V MIPI/CSI domain; HIGH powers the
	 * module. NULL when not declared in DT (other boards / stock adapters).
	 */
	struct gpio_desc         *enable_gpio;

	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl         *pixel_rate;
	struct v4l2_ctrl         *link_freq;
	struct v4l2_ctrl         *exposure;
	struct v4l2_ctrl         *vblank;
	struct v4l2_ctrl         *hblank;
	struct v4l2_ctrl         *vflip;
	struct v4l2_ctrl         *hflip;

	const struct imx708_mode *mode;
	struct mutex              mutex;
	bool                      streaming;
};

static inline struct imx708 *to_imx708(struct v4l2_subdev *sd)
{
	return container_of(sd, struct imx708, sd);
}

/* ------------------------------------------------------------------ */
/*  I2C helpers                                                         */
/* ------------------------------------------------------------------ */

static int imx708_read_reg(struct imx708 *imx708, u16 reg, u32 len, u32 *val)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	struct i2c_msg msgs[2];
	u8 addr_buf[2] = { reg >> 8, reg & 0xff };
	u8 data_buf[4] = { };
	int ret;

	if (len > 4)
		return -EINVAL;

	msgs[0].addr  = client->addr;
	msgs[0].flags = 0;
	msgs[0].len   = 2;
	msgs[0].buf   = addr_buf;

	msgs[1].addr  = client->addr;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len   = len;
	msgs[1].buf   = &data_buf[4 - len];

	ret = i2c_transfer(client->adapter, msgs, 2);
	if (ret != 2)
		return -EIO;

	*val = get_unaligned_be32(data_buf);
	return 0;
}

static int imx708_write_reg(struct imx708 *imx708, u16 reg, u32 len, u32 val)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	u8 buf[6];

	if (len > 4)
		return -EINVAL;

	put_unaligned_be16(reg, buf);
	put_unaligned_be32(val << (8 * (4 - len)), buf + 2);

	if (i2c_master_send(client, buf, len + 2) != len + 2)
		return -EIO;

	return 0;
}

static int imx708_write_regs(struct imx708 *imx708,
			     const struct imx708_reg *regs, u32 len)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	unsigned int i;
	int ret;

	for (i = 0; i < len; i++) {
		ret = imx708_write_reg(imx708, regs[i].address,
				       IMX708_REG_8BIT, regs[i].val);
		if (ret) {
			dev_err_ratelimited(&client->dev,
				"write reg 0x%04x failed: %d\n",
				regs[i].address, ret);
			return ret;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/*  Format helpers                                                       */
/* ------------------------------------------------------------------ */

static u32 imx708_get_format_code(struct imx708 *imx708)
{
	unsigned int idx;

	lockdep_assert_held(&imx708->mutex);

	idx = (imx708->vflip->val ? 2 : 0) | (imx708->hflip->val ? 1 : 0);
	return imx708_mbus_codes[idx];
}

static void imx708_update_pad_format(struct imx708 *imx708,
				     const struct imx708_mode *mode,
				     struct v4l2_subdev_format *fmt)
{
	fmt->format.width     = mode->width;
	fmt->format.height    = mode->height;
	fmt->format.code      = imx708_get_format_code(imx708);
	fmt->format.field     = V4L2_FIELD_NONE;
	fmt->format.colorspace = V4L2_COLORSPACE_RAW;
}

/* ------------------------------------------------------------------ */
/*  Controls                                                            */
/* ------------------------------------------------------------------ */

static int imx708_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx708 *imx708 =
		container_of(ctrl->handler, struct imx708, ctrl_handler);
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		int exp_max = imx708->mode->height + ctrl->val - IMX708_EXPOSURE_MIN;
		int exp_def = min(exp_max, IMX708_EXPOSURE_DEFAULT);

		__v4l2_ctrl_modify_range(imx708->exposure,
					 IMX708_EXPOSURE_MIN, exp_max,
					 IMX708_EXPOSURE_STEP, exp_def);
	}

	if (pm_runtime_get_if_in_use(&client->dev) == 0)
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		ret = imx708_write_reg(imx708, IMX708_REG_ANA_GAIN_H,
				       IMX708_REG_16BIT, ctrl->val);
		break;

	case V4L2_CID_EXPOSURE:
		ret = imx708_write_reg(imx708, IMX708_REG_EXPOSURE_H,
				       IMX708_REG_16BIT, ctrl->val);
		break;

	case V4L2_CID_DIGITAL_GAIN:
		ret = imx708_write_reg(imx708, IMX708_REG_DIG_GAIN_GLOBAL_H,
				       IMX708_REG_16BIT, ctrl->val);
		break;

	case V4L2_CID_VBLANK:
		ret = imx708_write_reg(imx708, IMX708_REG_FRAME_LEN_H,
				       IMX708_REG_16BIT,
				       imx708->mode->height + ctrl->val);
		break;

	case V4L2_CID_HFLIP:
	case V4L2_CID_VFLIP:
		ret = imx708_write_reg(imx708, IMX708_REG_ORIENTATION,
				       IMX708_REG_8BIT,
				       (imx708->hflip->val ? 1 : 0) |
				       (imx708->vflip->val ? 2 : 0));
		break;

	case V4L2_CID_TEST_PATTERN:
		ret = imx708_write_reg(imx708, IMX708_REG_TEST_PATTERN,
				       IMX708_REG_16BIT,
				       ctrl->val ? ctrl->val : 0);
		break;

	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops imx708_ctrl_ops = {
	.s_ctrl = imx708_set_ctrl,
};

static int imx708_init_controls(struct imx708 *imx708)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	struct v4l2_ctrl_handler *hdlr = &imx708->ctrl_handler;
	const struct imx708_mode *mode = imx708->mode;
	int exp_max, hblank, ret;
	static const s64 link_freqs[] = { IMX708_DEFAULT_LINK_FREQ };

	ret = v4l2_ctrl_handler_init(hdlr, 10);
	if (ret)
		return ret;

	mutex_init(&imx708->mutex);
	hdlr->lock = &imx708->mutex;

	imx708->pixel_rate = v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops,
					       V4L2_CID_PIXEL_RATE,
					       IMX708_PIXEL_RATE,
					       IMX708_PIXEL_RATE, 1,
					       IMX708_PIXEL_RATE);

	imx708->link_freq = v4l2_ctrl_new_int_menu(hdlr, &imx708_ctrl_ops,
						   V4L2_CID_LINK_FREQ,
						   ARRAY_SIZE(link_freqs) - 1,
						   0, link_freqs);
	if (imx708->link_freq)
		imx708->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	imx708->vblank = v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops,
					   V4L2_CID_VBLANK,
					   IMX708_VBLANK_MIN,
					   IMX708_VTS_MAX - mode->height, 1,
					   mode->vts_def - mode->height);

	hblank = mode->hts_def - mode->width;
	imx708->hblank = v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops,
					   V4L2_CID_HBLANK,
					   hblank, hblank, 1, hblank);
	if (imx708->hblank)
		imx708->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	exp_max = mode->vts_def - IMX708_EXPOSURE_MIN;
	imx708->exposure = v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops,
					     V4L2_CID_EXPOSURE,
					     IMX708_EXPOSURE_MIN, exp_max,
					     IMX708_EXPOSURE_STEP,
					     min(exp_max, IMX708_EXPOSURE_DEFAULT));

	v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
			  IMX708_ANA_GAIN_MIN, IMX708_ANA_GAIN_MAX,
			  IMX708_ANA_GAIN_STEP, IMX708_ANA_GAIN_DEFAULT);

	v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops, V4L2_CID_DIGITAL_GAIN,
			  IMX708_DGTL_GAIN_MIN, IMX708_DGTL_GAIN_MAX,
			  IMX708_DGTL_GAIN_STEP, IMX708_DGTL_GAIN_DEFAULT);

	imx708->hflip = v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops,
					  V4L2_CID_HFLIP, 0, 1, 1, 0);
	if (imx708->hflip)
		imx708->hflip->flags |= V4L2_CTRL_FLAG_MODIFY_LAYOUT;

	imx708->vflip = v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops,
					  V4L2_CID_VFLIP, 0, 1, 1, 0);
	if (imx708->vflip)
		imx708->vflip->flags |= V4L2_CTRL_FLAG_MODIFY_LAYOUT;

	v4l2_ctrl_new_std_menu_items(hdlr, &imx708_ctrl_ops,
				     V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(imx708_test_pattern_menu) - 1,
				     0, 0, imx708_test_pattern_menu);

	if (hdlr->error) {
		ret = hdlr->error;
		dev_err(&client->dev, "control init failed: %d\n", ret);
		goto error;
	}

	imx708->sd.ctrl_handler = hdlr;
	return 0;

error:
	v4l2_ctrl_handler_free(hdlr);
	mutex_destroy(&imx708->mutex);
	return ret;
}

static void imx708_free_controls(struct imx708 *imx708)
{
	v4l2_ctrl_handler_free(&imx708->ctrl_handler);
	mutex_destroy(&imx708->mutex);
}

/* ------------------------------------------------------------------ */
/*  Streaming                                                           */
/* ------------------------------------------------------------------ */

static int imx708_start_streaming(struct imx708 *imx708)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	int ret;

	ret = pm_runtime_get_sync(&client->dev);
	if (ret < 0) {
		pm_runtime_put_noidle(&client->dev);
		return ret;
	}

	ret = imx708_write_regs(imx708, imx708_common_regs,
				ARRAY_SIZE(imx708_common_regs));
	if (ret) {
		dev_err(&client->dev, "failed to write common regs\n");
		goto err_put;
	}

	ret = imx708_write_regs(imx708,
				imx708->mode->reg_list.regs,
				imx708->mode->reg_list.num_of_regs);
	if (ret) {
		dev_err(&client->dev, "failed to write mode regs\n");
		goto err_put;
	}

	ret = __v4l2_ctrl_handler_setup(&imx708->ctrl_handler);
	if (ret)
		goto err_put;

	ret = imx708_write_reg(imx708, IMX708_REG_MODE_SELECT,
			       IMX708_REG_8BIT, IMX708_MODE_STREAMING);
	if (ret)
		goto err_put;

	__v4l2_ctrl_grab(imx708->hflip, true);
	__v4l2_ctrl_grab(imx708->vflip, true);
	return 0;

err_put:
	pm_runtime_put(&client->dev);
	return ret;
}

static void imx708_stop_streaming(struct imx708 *imx708)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);

	imx708_write_reg(imx708, IMX708_REG_MODE_SELECT,
			 IMX708_REG_8BIT, IMX708_MODE_STANDBY);

	__v4l2_ctrl_grab(imx708->hflip, false);
	__v4l2_ctrl_grab(imx708->vflip, false);

	pm_runtime_put(&client->dev);
}

static int imx708_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct imx708 *imx708 = to_imx708(sd);
	int ret = 0;

	mutex_lock(&imx708->mutex);

	if (imx708->streaming == enable)
		goto out;

	if (enable)
		ret = imx708_start_streaming(imx708);
	else
		imx708_stop_streaming(imx708);

	if (!ret)
		imx708->streaming = enable;

out:
	mutex_unlock(&imx708->mutex);
	return ret;
}

/* ------------------------------------------------------------------ */
/*  Power management                                                    */
/* ------------------------------------------------------------------ */

/*
 * The Raspberry Pi Camera Module V3 carries its own 24 MHz oscillator and
 * RC-based POR reset, and (on a stock adapter) keeps its LDOs enabled. In
 * that configuration there is no host-side power line to toggle.
 *
 * On the Luckfox Pico Mini a custom adapter instead routes the module's
 * LDO-enable (camera FPC pin 17) to GPIO3_C5 (gpio117, 1.8 V MIPI/CSI
 * domain). When that optional "enable" GPIO is declared in DT we assert it
 * HIGH to power the module, then wait for it to settle. The line is optional:
 * when absent (enable_gpio == NULL) the assert/deassert are skipped and prior
 * behaviour is preserved (only the settle delay is longer).
 *
 * The settle is applied unconditionally and lengthened to ~25 ms so a cold
 * module reliably enumerates on first probe (see docs/imx708-enable-gpio-
 * wiring.md). The added ~20 ms of power-on latency is acceptable.
 */
static int imx708_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(to_i2c_client(dev));
	struct imx708 *imx708 = to_imx708(sd);

	if (imx708->enable_gpio)
		gpiod_set_value_cansleep(imx708->enable_gpio, 1);

	usleep_range(25000, 30000);	/* power/POR settling time */
	return 0;
}

static int imx708_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(to_i2c_client(dev));
	struct imx708 *imx708 = to_imx708(sd);

	if (imx708->enable_gpio)
		gpiod_set_value_cansleep(imx708->enable_gpio, 0);

	return 0;
}

static int __maybe_unused imx708_suspend(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx708 *imx708 = to_imx708(sd);

	mutex_lock(&imx708->mutex);
	if (imx708->streaming)
		imx708_stop_streaming(imx708);
	mutex_unlock(&imx708->mutex);

	return 0;
}

static int __maybe_unused imx708_resume(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx708 *imx708 = to_imx708(sd);
	int ret = 0;

	mutex_lock(&imx708->mutex);
	if (imx708->streaming)
		ret = imx708_start_streaming(imx708);
	mutex_unlock(&imx708->mutex);

	return ret;
}

/* ------------------------------------------------------------------ */
/*  Chip identification                                                  */
/* ------------------------------------------------------------------ */

static int imx708_identify_module(struct imx708 *imx708)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx708->sd);
	u32 val;
	int ret;

	ret = imx708_read_reg(imx708, IMX708_REG_CHIP_ID,
			      IMX708_REG_16BIT, &val);
	if (ret) {
		dev_err(&client->dev, "failed to read chip ID\n");
		return ret;
	}

	if (val != IMX708_CHIP_ID) {
		dev_err(&client->dev, "chip ID mismatch: expected 0x%04x got 0x%04x\n",
			IMX708_CHIP_ID, val);
		return -ENODEV;
	}

	dev_info(&client->dev, "IMX708 detected (chip ID 0x%04x)\n", val);
	return 0;
}

/* ------------------------------------------------------------------ */
/*  V4L2 subdev ops                                                     */
/* ------------------------------------------------------------------ */

static int imx708_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct imx708 *imx708 = to_imx708(sd);
	struct v4l2_mbus_framefmt *try_fmt;
	struct v4l2_rect *try_crop;

	mutex_lock(&imx708->mutex);

	try_fmt = v4l2_subdev_get_try_format(sd, fh->pad, 0);
	try_fmt->width     = supported_modes[0].width;
	try_fmt->height    = supported_modes[0].height;
	try_fmt->code      = imx708_get_format_code(imx708);
	try_fmt->field     = V4L2_FIELD_NONE;
	try_fmt->colorspace = V4L2_COLORSPACE_RAW;

	try_crop = v4l2_subdev_get_try_crop(sd, fh->pad, 0);
	try_crop->left   = IMX708_PIXEL_ARRAY_LEFT;
	try_crop->top    = IMX708_PIXEL_ARRAY_TOP;
	try_crop->width  = IMX708_PIXEL_ARRAY_WIDTH;
	try_crop->height = IMX708_PIXEL_ARRAY_HEIGHT;

	mutex_unlock(&imx708->mutex);
	return 0;
}

static int imx708_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_pad_config *cfg,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index >= ARRAY_SIZE(imx708_mbus_codes) / 4)
		return -EINVAL;

	code->code = imx708_mbus_codes[code->index * 4];
	return 0;
}

static int imx708_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_pad_config *cfg,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(supported_modes))
		return -EINVAL;

	fse->min_width  = supported_modes[fse->index].width;
	fse->max_width  = fse->min_width;
	fse->min_height = supported_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static int imx708_get_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_pad_config *cfg,
				 struct v4l2_subdev_format *fmt)
{
	struct imx708 *imx708 = to_imx708(sd);

	mutex_lock(&imx708->mutex);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		struct v4l2_mbus_framefmt *try_fmt =
			v4l2_subdev_get_try_format(sd, cfg, fmt->pad);
		try_fmt->code = imx708_get_format_code(imx708);
		fmt->format   = *try_fmt;
	} else {
		imx708_update_pad_format(imx708, imx708->mode, fmt);
	}

	mutex_unlock(&imx708->mutex);
	return 0;
}

static int imx708_set_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_pad_config *cfg,
				 struct v4l2_subdev_format *fmt)
{
	struct imx708 *imx708 = to_imx708(sd);
	const struct imx708_mode *mode;
	int hblank;

	mutex_lock(&imx708->mutex);

	mode = v4l2_find_nearest_size(supported_modes,
				      ARRAY_SIZE(supported_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);

	imx708_update_pad_format(imx708, mode, fmt);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		*v4l2_subdev_get_try_format(sd, cfg, fmt->pad) = fmt->format;
	} else if (imx708->mode != mode) {
		imx708->mode = mode;

		__v4l2_ctrl_modify_range(imx708->vblank,
					 IMX708_VBLANK_MIN,
					 IMX708_VTS_MAX - mode->height, 1,
					 mode->vts_def - mode->height);
		__v4l2_ctrl_s_ctrl(imx708->vblank, mode->vts_def - mode->height);

		hblank = mode->hts_def - mode->width;
		__v4l2_ctrl_modify_range(imx708->hblank,
					 hblank, hblank, 1, hblank);
	}

	mutex_unlock(&imx708->mutex);
	return 0;
}

static int imx708_get_selection(struct v4l2_subdev *sd,
				struct v4l2_subdev_pad_config *cfg,
				struct v4l2_subdev_selection *sel)
{
	struct imx708 *imx708 = to_imx708(sd);

	switch (sel->target) {
	case V4L2_SEL_TGT_CROP: {
		const struct v4l2_rect *crop;

		mutex_lock(&imx708->mutex);
		if (sel->which == V4L2_SUBDEV_FORMAT_TRY)
			crop = v4l2_subdev_get_try_crop(sd, cfg, sel->pad);
		else
			crop = &imx708->mode->crop;
		sel->r = *crop;
		mutex_unlock(&imx708->mutex);
		return 0;
	}

	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r.top    = 0;
		sel->r.left   = 0;
		sel->r.width  = IMX708_NATIVE_WIDTH;
		sel->r.height = IMX708_NATIVE_HEIGHT;
		return 0;
	}

	/*
	 * V4L2 convention reports CROP_BOUNDS in the sensor's full
	 * pixel-array coordinates, but the Rockchip rkcif driver compares
	 * those bounds directly against the post-binning format size and
	 * rejects streamon if the bounds are larger ("crop size is bigger
	 * than input"). Returning -EINVAL here makes rkcif fall back to
	 * the format size, which matches the binned output we produce.
	 */

	return -EINVAL;
}

static int imx708_get_mbus_config(struct v4l2_subdev *sd, unsigned int pad,
				  struct v4l2_mbus_config *config)
{
	config->type  = V4L2_MBUS_CSI2_DPHY;
	config->flags = V4L2_MBUS_CSI2_2_LANE |
			V4L2_MBUS_CSI2_CHANNEL_0 |
			V4L2_MBUS_CSI2_CONTINUOUS_CLOCK;
	return 0;
}

static const struct v4l2_subdev_core_ops imx708_core_ops = {
	.subscribe_event   = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

/*
 * rkcif's update_sensor_info path calls g_frame_interval and treats
 * -ENOIOCTLCMD as -EPROBE_DEFER, which blocks every open() on the
 * /dev/video* nodes until the sensor reports an interval. We only
 * support one mode (~30 fps), so report it directly.
 */
static int imx708_g_frame_interval(struct v4l2_subdev *sd,
				   struct v4l2_subdev_frame_interval *fi)
{
	fi->interval.numerator   = 1;
	fi->interval.denominator = 30;
	return 0;
}

static const struct v4l2_subdev_video_ops imx708_video_ops = {
	.s_stream         = imx708_set_stream,
	.g_frame_interval = imx708_g_frame_interval,
};

static const struct v4l2_subdev_pad_ops imx708_pad_ops = {
	.enum_mbus_code  = imx708_enum_mbus_code,
	.enum_frame_size = imx708_enum_frame_size,
	.get_fmt         = imx708_get_pad_format,
	.set_fmt         = imx708_set_pad_format,
	.get_selection   = imx708_get_selection,
	.get_mbus_config = imx708_get_mbus_config,
};

static const struct v4l2_subdev_ops imx708_subdev_ops = {
	.core  = &imx708_core_ops,
	.video = &imx708_video_ops,
	.pad   = &imx708_pad_ops,
};

static const struct v4l2_subdev_internal_ops imx708_internal_ops = {
	.open = imx708_open,
};

/* ------------------------------------------------------------------ */
/*  DT endpoint validation                                              */
/* ------------------------------------------------------------------ */

static int imx708_check_hwcfg(struct device *dev)
{
	struct fwnode_handle *endpoint;
	struct v4l2_fwnode_endpoint ep_cfg = {
		.bus_type = V4L2_MBUS_CSI2_DPHY,
	};
	int ret = -EINVAL;

	endpoint = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!endpoint) {
		dev_err(dev, "endpoint node not found\n");
		return -EINVAL;
	}

	if (v4l2_fwnode_endpoint_alloc_parse(endpoint, &ep_cfg)) {
		dev_err(dev, "could not parse endpoint\n");
		goto out;
	}

	if (ep_cfg.bus.mipi_csi2.num_data_lanes != 2) {
		dev_err(dev, "only 2 data lanes supported\n");
		goto out;
	}

	if (!ep_cfg.nr_of_link_frequencies) {
		dev_err(dev, "link-frequencies not found in DT\n");
		goto out;
	}

	if (ep_cfg.nr_of_link_frequencies != 1 ||
	    ep_cfg.link_frequencies[0] != IMX708_DEFAULT_LINK_FREQ) {
		dev_err(dev, "unsupported link frequency %lld (expected %lld)\n",
			ep_cfg.link_frequencies[0], IMX708_DEFAULT_LINK_FREQ);
		goto out;
	}

	ret = 0;

out:
	v4l2_fwnode_endpoint_free(&ep_cfg);
	fwnode_handle_put(endpoint);
	return ret;
}

/* ------------------------------------------------------------------ */
/*  Probe / remove                                                       */
/* ------------------------------------------------------------------ */

static int imx708_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct imx708 *imx708;
	int ret;

	imx708 = devm_kzalloc(dev, sizeof(*imx708), GFP_KERNEL);
	if (!imx708)
		return -ENOMEM;

	v4l2_i2c_subdev_init(&imx708->sd, client, &imx708_subdev_ops);

	ret = imx708_check_hwcfg(dev);
	if (ret)
		return ret;

	/*
	 * Optional camera power-enable line (Pico Mini custom adapter only).
	 * Absent on other boards / stock adapters -> NULL, probe still succeeds.
	 * Acquired before imx708_power_on() so the assert happens on power-up.
	 */
	imx708->enable_gpio = devm_gpiod_get_optional(dev, "enable",
						      GPIOD_OUT_LOW);
	if (IS_ERR(imx708->enable_gpio))
		return PTR_ERR(imx708->enable_gpio);

	/* Power on: assert the enable line (if present) and let it settle. */
	ret = imx708_power_on(dev);
	if (ret)
		return ret;

	ret = imx708_identify_module(imx708);
	if (ret)
		goto err_power_off;

	imx708->mode = &supported_modes[0];

	/*
	 * The sensor must briefly enter streaming then return to standby
	 * so the MIPI transmitter reaches LP-11 state before the CSI
	 * receiver is enabled.
	 */
	ret = imx708_write_reg(imx708, IMX708_REG_MODE_SELECT,
			       IMX708_REG_8BIT, IMX708_MODE_STREAMING);
	if (ret)
		goto err_power_off;
	usleep_range(100, 200);

	ret = imx708_write_reg(imx708, IMX708_REG_MODE_SELECT,
			       IMX708_REG_8BIT, IMX708_MODE_STANDBY);
	if (ret)
		goto err_power_off;
	usleep_range(100, 200);

	ret = imx708_init_controls(imx708);
	if (ret)
		goto err_power_off;

	imx708->sd.internal_ops      = &imx708_internal_ops;
	imx708->sd.flags             |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	imx708->sd.entity.function    = MEDIA_ENT_F_CAM_SENSOR;
	imx708->pad.flags             = MEDIA_PAD_FL_SOURCE;

	imx708->fmt.width      = supported_modes[0].width;
	imx708->fmt.height     = supported_modes[0].height;
	imx708->fmt.code       = MEDIA_BUS_FMT_SRGGB10_1X10;
	imx708->fmt.field      = V4L2_FIELD_NONE;
	imx708->fmt.colorspace = V4L2_COLORSPACE_RAW;

	ret = media_entity_pads_init(&imx708->sd.entity, 1, &imx708->pad);
	if (ret) {
		dev_err(dev, "failed to init entity pads: %d\n", ret);
		goto err_ctrl_free;
	}

	ret = v4l2_async_register_subdev_sensor_common(&imx708->sd);
	if (ret) {
		dev_err(dev, "failed to register subdev: %d\n", ret);
		goto err_media_entity;
	}

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);

	return 0;

err_media_entity:
	media_entity_cleanup(&imx708->sd.entity);
err_ctrl_free:
	imx708_free_controls(imx708);
err_power_off:
	imx708_power_off(dev);
	return ret;
}

static int imx708_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx708 *imx708 = to_imx708(sd);

	v4l2_async_unregister_subdev(sd);
	media_entity_cleanup(&sd->entity);
	imx708_free_controls(imx708);

	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		imx708_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);

	return 0;
}

static const struct of_device_id imx708_dt_ids[] = {
	{ .compatible = "sony,imx708" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, imx708_dt_ids);

static const struct dev_pm_ops imx708_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(imx708_suspend, imx708_resume)
	SET_RUNTIME_PM_OPS(imx708_power_off, imx708_power_on, NULL)
};

static struct i2c_driver imx708_i2c_driver = {
	.driver = {
		.name           = "imx708",
		.of_match_table = imx708_dt_ids,
		.pm             = &imx708_pm_ops,
	},
	.probe_new = imx708_probe,
	.remove    = imx708_remove,
};

module_i2c_driver(imx708_i2c_driver);

MODULE_AUTHOR("Raspberry Pi Ltd");
MODULE_DESCRIPTION("Sony IMX708 sensor driver (LuckFox Pico Mini B)");
MODULE_LICENSE("GPL");
