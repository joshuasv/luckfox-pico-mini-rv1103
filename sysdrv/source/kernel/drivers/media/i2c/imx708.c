// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sony IMX708 CMOS Image Sensor Driver
 *
 * Adapted for LuckFox Pico Mini B + Raspberry Pi Camera Module V3.
 *
 * Hardware assumptions:
 *  - No external clock: camera board provides 24 MHz crystal oscillator
 *  - No reset GPIO: camera board has RC-based POR circuit
 *  - No power supply control: camera board LDOs always enabled via 3V3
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

/* Pixel array size (native, including optical black) */
#define IMX708_NATIVE_WIDTH		4624U
#define IMX708_NATIVE_HEIGHT		2616U

/* Active pixel array */
#define IMX708_PIXEL_ARRAY_LEFT		8U
#define IMX708_PIXEL_ARRAY_TOP		16U
#define IMX708_PIXEL_ARRAY_WIDTH	4608U
#define IMX708_PIXEL_ARRAY_HEIGHT	2592U

/* Link frequency and derived pixel rate for 2-lane, RAW10, 450 MHz */
#define IMX708_DEFAULT_LINK_FREQ	450000000LL
#define IMX708_PIXEL_RATE		180000000ULL

/* HMAX / VMAX for 2304x1296 @ ~30 fps with 180 MHz pixel clock */
#define IMX708_2304_1296_HMAX		4000
#define IMX708_2304_1296_VMAX		1500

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
 * Common registers written once on every stream-start, before the
 * mode-specific table.  PLL is configured for:
 *   VT path : 24 MHz × 30 / (pre=4 × sys=1 × pix=1) = 180 MHz pixel clock
 *   OP path : 24 MHz × 75 / (pre=4 × sys=2)         = 225 MHz → 450 Mbps/lane
 *
 * Undocumented tuning registers (0x38xx / 0x39xx) sourced from
 * raspberrypi/linux imx708.c should be appended here.
 */
static const struct imx708_reg imx708_common_regs[] = {
	/* MIPI: 2 data lanes, DPHY auto */
	{0x0114, 0x01},
	{0x0128, 0x00},

	/* External clock: 24.000 MHz (0x1800 in SMIA MHz×256 format) */
	{0x012A, 0x18},
	{0x012B, 0x00},

	/* VT PLL: pre=4, MPY=30, sys=1, pix=1 → 180 MHz pixel clock */
	{0x0301, 0x01},
	{0x0303, 0x01},
	{0x0305, 0x04},
	{0x0306, 0x00},
	{0x0307, 0x1E},

	/* OP PLL: pre=4, MPY=75, sys=2 → 225 MHz OP sys → 450 Mbps/lane */
	{0x0309, 0x0A},
	{0x030B, 0x02},
	{0x030D, 0x04},
	{0x030E, 0x00},
	{0x030F, 0x4B},
	{0x0310, 0x01},

	/* Output data format: RAW10 */
	{0x0112, 0x0A},
	{0x0113, 0x0A},
};

/*
 * 2304 × 1296 @ ~30 fps
 * 2 × 2 pixel binning across the full 4608 × 2592 active array.
 * HMAX = 4000, VMAX = 1500 → pixel_clock / (HMAX × VMAX) = 30 fps
 */
static const struct imx708_reg mode_2304x1296_regs[] = {
	/* Readout rectangle: full active array */
	{0x0164, 0x00}, {0x0165, 0x00},	/* X_ADD_STA = 0 */
	{0x0166, 0x11}, {0x0167, 0xFF},	/* X_ADD_END = 4607 */
	{0x0168, 0x00}, {0x0169, 0x00},	/* Y_ADD_STA = 0 */
	{0x016A, 0x0A}, {0x016B, 0x1F},	/* Y_ADD_END = 2591 */

	/* Output size */
	{0x016C, 0x09}, {0x016D, 0x00},	/* X_OUTPUT = 2304 */
	{0x016E, 0x05}, {0x016F, 0x10},	/* Y_OUTPUT = 1296 */

	/* Subsampling increments */
	{0x0170, 0x01}, {0x0171, 0x01},	/* X_EVEN/ODD_INC */
	{0x0172, 0x00},			/* orientation: no flip */
	{0x0174, 0x01},			/* BIN_H: 2× */
	{0x0175, 0x01},			/* BIN_V: 2× */
	{0x0176, 0x01},			/* BIN_TYPE_H: average */
	{0x0177, 0x01},			/* BIN_TYPE_V: average */

	/* Frame / line length */
	{0x0160, 0x05}, {0x0161, 0xDC},	/* VMAX = 1500 */
	{0x0162, 0x0F}, {0x0163, 0xA0},	/* HMAX = 4000 */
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

	v4l2_ctrl_new_std(hdlr, &imx708_ctrl_ops, V4L2_CID_TEST_PATTERN,
			  0, 4, 1, 0);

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
 * The Raspberry Pi Camera Module V3 manages its own power (24 MHz
 * oscillator, 1.8 V / 2.8 V LDOs, POR reset) on the camera board.
 * The host only provides 3.3 V via the FPC; there is nothing for us
 * to toggle here.  We add a short delay to let the sensor settle
 * after any power transition during probe.
 */
static int imx708_power_on(struct device *dev)
{
	usleep_range(6200, 7200);	/* POR settling time */
	return 0;
}

static int imx708_power_off(struct device *dev)
{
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

	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		sel->r.top    = IMX708_PIXEL_ARRAY_TOP;
		sel->r.left   = IMX708_PIXEL_ARRAY_LEFT;
		sel->r.width  = IMX708_PIXEL_ARRAY_WIDTH;
		sel->r.height = IMX708_PIXEL_ARRAY_HEIGHT;
		return 0;
	}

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

static const struct v4l2_subdev_video_ops imx708_video_ops = {
	.s_stream = imx708_set_stream,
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

	/* Power on (just a POR settling delay; camera board self-manages) */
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
