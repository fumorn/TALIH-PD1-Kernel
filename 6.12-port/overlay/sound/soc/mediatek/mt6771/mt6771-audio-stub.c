// SPDX-License-Identifier: GPL-2.0
/*
 * MT6771 ALSA SoC stub sound card for the vendor audio HAL bring-up.
 *
 * Purpose: expose the ALSA card id ("mtsndcard" derived from "mt-snd-card"),
 * the legacy MTK PCM stream names (MultiMedia1_PLayback, MultiMedia1_Capture,
 * Deep_Buffer_PLayback) and the mixer controls referenced by
 * /vendor/etc/audio_device.xml, without touching real audio hardware.
 *
 * This is a bring-up stub only. It does not program the AFE, clocks or the
 * MT6358 codec; playback consumes data at the requested rate and capture
 * returns whatever is in the managed buffer (zero-filled).
 */

#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <linux/types.h>
#include <sound/core.h>
#include <sound/control.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/soc-component.h>
#include <sound/soc-dai.h>
#include <sound/soc-dapm.h>

#define MT6771_STUB_CARD_NAME "mt-snd-card"

#define MT6771_STUB_FORMATS \
	(SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE | \
	 SNDRV_PCM_FMTBIT_S32_LE)
#define MT6771_STUB_RATE_MIN 8000
#define MT6771_STUB_RATE_MAX 48000

/*
 * Enum strings are taken from the vendor 4.14 mt6358 codec driver and from
 * /vendor/etc/audio_device.xml. The vendor HAL uses tinyalsa's
 * mixer_ctl_set_enum_by_string() and therefore needs the exact item strings.
 */
static const char *const onoff_texts[] = { "Off", "On" };
static const char *const speaker_class_texts[] = { "CLASSAB", "RECEIVER" };
static const char *const mic_mode_texts[] = {
	"ACCMODE", "DCCMODE", "DMIC", "DCCECMDIFFMODE",
	"DCCECMSINGLEMODE",
};
static const char *const mic_source_texts[] = {
	"ADC1", "ADC2", "ADC3", "ADC4",
};
static const char *const preamp_texts[] = {
	"OPEN", "IN_ADC1", "IN_ADC2", "IN_ADC3",
};
static const char *const pga_gain_texts[] = {
	"8Db", "7Db", "6Db", "5Db", "4Db", "3Db", "2Db", "1Db", "0Db",
	"-1Db", "-2Db", "-3Db", "-4Db", "-5Db", "-6Db", "-7Db", "-8Db",
	"-9Db", "-10Db", "-40Db",
};
static const char *const ul_pga_gain_texts[] = {
	"0Db", "6Db", "12Db", "18Db", "24Db", "30Db",
};
static const char *const i2s0_sidegen_texts[] = {
	"Off", "On8000", "On16000", "On32000", "On44100", "On48000",
	"On96000", "On192000",
};
static const char *const ext_echoref_texts[] = {
	"Off", "MD1", "MD3", "SCP",
};

struct mt6771_stub_ctl {
	struct soc_enum e;
	unsigned int value;
};

#define MT6771_STUB_ENUM(_name, _texts, _def) \
	static struct mt6771_stub_ctl _name = { \
		.e = SOC_ENUM_SINGLE_EXT(ARRAY_SIZE(_texts), _texts), \
		.value = (_def), \
	}

/* 18 controls used by /vendor/etc/audio_device.xml */
MT6771_STUB_ENUM(ctl_speaker_class, speaker_class_texts, 0);
MT6771_STUB_ENUM(ctl_amp_r, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_amp_l, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_voice_amp, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_speaker_amp, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_headset_speaker_amp, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_ext_speaker_amp, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_spk_enable, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_mic_source1, mic_source_texts, 0);
MT6771_STUB_ENUM(ctl_adc1, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_adc2, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_preamp1, preamp_texts, 0);
MT6771_STUB_ENUM(ctl_preamp2, preamp_texts, 0);
MT6771_STUB_ENUM(ctl_sidetone, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_mic1_mode, mic_mode_texts, 0);
MT6771_STUB_ENUM(ctl_mic2_mode, mic_mode_texts, 0);
MT6771_STUB_ENUM(ctl_mic3_mode, mic_mode_texts, 0);
MT6771_STUB_ENUM(ctl_mic4_mode, mic_mode_texts, 0);

/*
 * Extra controls the vendor HAL probes during startup (seen in the test183
 * logcat: Receiver_Speaker_Switch, Audio_ExtCodec_EchoRef_Switch,
 * Audio_i2s0_hd_Switch, BTCVSD Bypass Switch, Handset/Headset PGA gain,
 * Audio_PGAx_Setting).
 */
MT6771_STUB_ENUM(ctl_receiver_speaker, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_i2s0_hd, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_i2s0_sidegen, i2s0_sidegen_texts, 0);
MT6771_STUB_ENUM(ctl_ext_echoref, ext_echoref_texts, 0);
MT6771_STUB_ENUM(ctl_btcvsd_bypass, onoff_texts, 0);
MT6771_STUB_ENUM(ctl_handset_pga, pga_gain_texts, 8);
MT6771_STUB_ENUM(ctl_headset_pgal, pga_gain_texts, 8);
MT6771_STUB_ENUM(ctl_headset_pgar, pga_gain_texts, 8);
MT6771_STUB_ENUM(ctl_pga1, ul_pga_gain_texts, 0);
MT6771_STUB_ENUM(ctl_pga2, ul_pga_gain_texts, 0);
MT6771_STUB_ENUM(ctl_ul_lr_swap, onoff_texts, 0);

static int mt6771_stub_enum_get(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct mt6771_stub_ctl *ctl =
		(struct mt6771_stub_ctl *)kcontrol->private_value;

	ucontrol->value.enumerated.item[0] = ctl->value;
	return 0;
}

static int mt6771_stub_enum_put(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct mt6771_stub_ctl *ctl =
		(struct mt6771_stub_ctl *)kcontrol->private_value;
	unsigned int val = ucontrol->value.enumerated.item[0];

	if (val >= ctl->e.items)
		return -EINVAL;

	ctl->value = val;
	return 1;
}

#define MT6771_STUB_CTL(_name, _ctl) \
	SOC_ENUM_EXT(_name, _ctl, mt6771_stub_enum_get, mt6771_stub_enum_put)

static const struct snd_kcontrol_new mt6771_stub_controls[] = {
	/* 18 controls from /vendor/etc/audio_device.xml */
	MT6771_STUB_CTL("Audio_Speaker_class_Switch", ctl_speaker_class),
	MT6771_STUB_CTL("Audio_Amp_R_Switch", ctl_amp_r),
	MT6771_STUB_CTL("Audio_Amp_L_Switch", ctl_amp_l),
	MT6771_STUB_CTL("Voice_Amp_Switch", ctl_voice_amp),
	MT6771_STUB_CTL("Speaker_Amp_Switch", ctl_speaker_amp),
	MT6771_STUB_CTL("Headset_Speaker_Amp_Switch", ctl_headset_speaker_amp),
	MT6771_STUB_CTL("Ext_Speaker_Amp_Switch", ctl_ext_speaker_amp),
	MT6771_STUB_CTL("Spk_Enable", ctl_spk_enable),
	MT6771_STUB_CTL("Audio_MicSource1_Setting", ctl_mic_source1),
	MT6771_STUB_CTL("Audio_ADC_1_Switch", ctl_adc1),
	MT6771_STUB_CTL("Audio_ADC_2_Switch", ctl_adc2),
	MT6771_STUB_CTL("Audio_Preamp1_Switch", ctl_preamp1),
	MT6771_STUB_CTL("Audio_Preamp2_Switch", ctl_preamp2),
	MT6771_STUB_CTL("Audio_Sidetone_Switch", ctl_sidetone),
	MT6771_STUB_CTL("Audio_MIC1_Mode_Select", ctl_mic1_mode),
	MT6771_STUB_CTL("Audio_MIC2_Mode_Select", ctl_mic2_mode),
	MT6771_STUB_CTL("Audio_MIC3_Mode_Select", ctl_mic3_mode),
	MT6771_STUB_CTL("Audio_MIC4_Mode_Select", ctl_mic4_mode),
	/* Extra controls observed in test183 startup logs */
	MT6771_STUB_CTL("Receiver_Speaker_Switch", ctl_receiver_speaker),
	MT6771_STUB_CTL("Audio_i2s0_hd_Switch", ctl_i2s0_hd),
	MT6771_STUB_CTL("Audio_i2s0_SideGen_Switch", ctl_i2s0_sidegen),
	MT6771_STUB_CTL("Audio_ExtCodec_EchoRef_Switch", ctl_ext_echoref),
	MT6771_STUB_CTL("BTCVSD Bypass Switch", ctl_btcvsd_bypass),
	MT6771_STUB_CTL("Handset_PGA_GAIN", ctl_handset_pga),
	MT6771_STUB_CTL("Headset_PGAL_GAIN", ctl_headset_pgal),
	MT6771_STUB_CTL("Headset_PGAR_GAIN", ctl_headset_pgar),
	MT6771_STUB_CTL("Audio_PGA1_Setting", ctl_pga1),
	MT6771_STUB_CTL("Audio_PGA2_Setting", ctl_pga2),
	MT6771_STUB_CTL("Audio_UL_LR_Swap", ctl_ul_lr_swap),
};

static struct snd_soc_dai_driver mt6771_afe_stub_dais[] = {
	{
		.name = "mt-soc-dl1dai-driver",
		.playback = {
			.stream_name = "DL1 Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_CONTINUOUS,
			.rate_min = MT6771_STUB_RATE_MIN,
			.rate_max = MT6771_STUB_RATE_MAX,
			.formats = MT6771_STUB_FORMATS,
		},
	},
	{
		.name = "mt-soc-ul1dai-driver",
		.capture = {
			.stream_name = "UL1 Capture",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_CONTINUOUS,
			.rate_min = MT6771_STUB_RATE_MIN,
			.rate_max = MT6771_STUB_RATE_MAX,
			.formats = MT6771_STUB_FORMATS,
		},
	},
	{
		.name = "mt-soc-dl2dai-driver",
		.playback = {
			.stream_name = "DL2 Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_CONTINUOUS,
			.rate_min = MT6771_STUB_RATE_MIN,
			.rate_max = MT6771_STUB_RATE_MAX,
			.formats = MT6771_STUB_FORMATS,
		},
	},
};

static struct snd_soc_dai_driver mt6771_codec_stub_dais[] = {
	{
		.name = "mt-soc-codec-tx-dai",
		.playback = {
			.stream_name = "Codec TX Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_CONTINUOUS,
			.rate_min = MT6771_STUB_RATE_MIN,
			.rate_max = MT6771_STUB_RATE_MAX,
			.formats = MT6771_STUB_FORMATS,
		},
	},
	{
		.name = "mt-soc-codec-rx-dai",
		.capture = {
			.stream_name = "Codec RX Capture",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_CONTINUOUS,
			.rate_min = MT6771_STUB_RATE_MIN,
			.rate_max = MT6771_STUB_RATE_MAX,
			.formats = MT6771_STUB_FORMATS,
		},
	},
	{
		.name = "mt-soc-codec-deepbuffer-tx-dai",
		.playback = {
			.stream_name = "Codec DeepBuffer TX Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_CONTINUOUS,
			.rate_min = MT6771_STUB_RATE_MIN,
			.rate_max = MT6771_STUB_RATE_MAX,
			.formats = MT6771_STUB_FORMATS,
		},
	},
};

struct mt6771_stub_stream {
	struct timer_list timer;
	struct snd_pcm_substream *substream;
	unsigned int period_ms;
	unsigned long start_jiffies;
	bool running;
};

static const struct snd_pcm_hardware mt6771_stub_pcm_hw = {
	.info = SNDRV_PCM_INFO_INTERLEAVED |
		SNDRV_PCM_INFO_BLOCK_TRANSFER |
		SNDRV_PCM_INFO_MMAP |
		SNDRV_PCM_INFO_MMAP_VALID,
	.formats = MT6771_STUB_FORMATS,
	.rates = SNDRV_PCM_RATE_CONTINUOUS,
	.rate_min = MT6771_STUB_RATE_MIN,
	.rate_max = MT6771_STUB_RATE_MAX,
	.channels_min = 1,
	.channels_max = 2,
	.buffer_bytes_max = 128 * 1024,
	.period_bytes_min = 1024,
	.period_bytes_max = 32 * 1024,
	.periods_min = 2,
	.periods_max = 16,
};

static void mt6771_stub_timer_fn(struct timer_list *t)
{
	struct mt6771_stub_stream *st = from_timer(st, t, timer);

	if (!READ_ONCE(st->running) || !st->substream)
		return;

	snd_pcm_period_elapsed(st->substream);

	if (READ_ONCE(st->running))
		mod_timer(&st->timer, jiffies + msecs_to_jiffies(st->period_ms));
}

static int mt6771_stub_pcm_construct(struct snd_soc_component *component,
				     struct snd_soc_pcm_runtime *rtd)
{
	snd_pcm_set_managed_buffer_all(rtd->pcm, SNDRV_DMA_TYPE_CONTINUOUS,
				       NULL, 64 * 1024, 128 * 1024);
	return 0;
}

static int mt6771_stub_pcm_open(struct snd_soc_component *component,
				struct snd_pcm_substream *substream)
{
	struct mt6771_stub_stream *st;

	st = kzalloc(sizeof(*st), GFP_KERNEL);
	if (!st)
		return -ENOMEM;

	st->substream = substream;
	st->period_ms = 20;
	timer_setup(&st->timer, mt6771_stub_timer_fn, 0);
	substream->runtime->private_data = st;

	snd_soc_set_runtime_hwparams(substream, &mt6771_stub_pcm_hw);
	return 0;
}

static int mt6771_stub_pcm_close(struct snd_soc_component *component,
				 struct snd_pcm_substream *substream)
{
	struct mt6771_stub_stream *st = substream->runtime->private_data;

	if (!st)
		return 0;

	WRITE_ONCE(st->running, false);
	timer_delete_sync(&st->timer);
	substream->runtime->private_data = NULL;
	kfree(st);
	return 0;
}

static int mt6771_stub_pcm_hw_params(struct snd_soc_component *component,
				     struct snd_pcm_substream *substream,
				     struct snd_pcm_hw_params *params)
{
	struct mt6771_stub_stream *st = substream->runtime->private_data;
	unsigned int rate = params_rate(params);
	unsigned int period_size = params_period_size(params);

	if (st && rate) {
		st->period_ms = (unsigned int)((u64)period_size * 1000 / rate);
		if (!st->period_ms)
			st->period_ms = 1;
	}
	return 0;
}

static int mt6771_stub_pcm_hw_free(struct snd_soc_component *component,
				   struct snd_pcm_substream *substream)
{
	struct mt6771_stub_stream *st = substream->runtime->private_data;

	if (st) {
		WRITE_ONCE(st->running, false);
		timer_delete_sync(&st->timer);
	}
	return 0;
}

static int mt6771_stub_pcm_prepare(struct snd_soc_component *component,
				   struct snd_pcm_substream *substream)
{
	struct mt6771_stub_stream *st = substream->runtime->private_data;

	if (st) {
		WRITE_ONCE(st->running, false);
		timer_delete(&st->timer);
	}
	return 0;
}

static int mt6771_stub_pcm_trigger(struct snd_soc_component *component,
				   struct snd_pcm_substream *substream, int cmd)
{
	struct mt6771_stub_stream *st = substream->runtime->private_data;

	if (!st)
		return 0;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		st->start_jiffies = jiffies;
		WRITE_ONCE(st->running, true);
		mod_timer(&st->timer,
			  jiffies + msecs_to_jiffies(st->period_ms));
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		WRITE_ONCE(st->running, false);
		timer_delete(&st->timer);
		break;
	default:
		break;
	}
	return 0;
}

static snd_pcm_uframes_t mt6771_stub_pcm_pointer(
	struct snd_soc_component *component,
	struct snd_pcm_substream *substream)
{
	struct snd_pcm_runtime *runtime = substream->runtime;
	struct mt6771_stub_stream *st = runtime->private_data;
	u64 elapsed_ms;
	u64 frames;

	if (!st || !READ_ONCE(st->running) || !runtime->rate ||
	    !runtime->buffer_size)
		return 0;

	elapsed_ms = jiffies_to_msecs(jiffies - st->start_jiffies);
	frames = elapsed_ms * runtime->rate / 1000;
	return (snd_pcm_uframes_t)(frames % runtime->buffer_size);
}

static const struct snd_soc_component_driver mt6771_afe_stub_component = {
	.name = "mt6771-afe-stub",
	.pcm_construct = mt6771_stub_pcm_construct,
	.open = mt6771_stub_pcm_open,
	.close = mt6771_stub_pcm_close,
	.hw_params = mt6771_stub_pcm_hw_params,
	.hw_free = mt6771_stub_pcm_hw_free,
	.prepare = mt6771_stub_pcm_prepare,
	.trigger = mt6771_stub_pcm_trigger,
	.pointer = mt6771_stub_pcm_pointer,
};

static const struct snd_soc_component_driver mt6771_codec_stub_component = {
	.name = "mt6771-codec-stub",
	.controls = mt6771_stub_controls,
	.num_controls = ARRAY_SIZE(mt6771_stub_controls),
	.idle_bias_on = 1,
	.use_pmdown_time = 1,
	.endianness = 1,
};

SND_SOC_DAILINK_DEF(mm1_cpu,
	DAILINK_COMP_ARRAY(COMP_CPU("mt-soc-dl1dai-driver")));
SND_SOC_DAILINK_DEF(mm1_codec,
	DAILINK_COMP_ARRAY(COMP_CODEC("mt6771-codec-stub",
				      "mt-soc-codec-tx-dai")));
SND_SOC_DAILINK_DEF(ul1_cpu,
	DAILINK_COMP_ARRAY(COMP_CPU("mt-soc-ul1dai-driver")));
SND_SOC_DAILINK_DEF(ul1_codec,
	DAILINK_COMP_ARRAY(COMP_CODEC("mt6771-codec-stub",
				      "mt-soc-codec-rx-dai")));
SND_SOC_DAILINK_DEF(db_cpu,
	DAILINK_COMP_ARRAY(COMP_CPU("mt-soc-dl2dai-driver")));
SND_SOC_DAILINK_DEF(db_codec,
	DAILINK_COMP_ARRAY(COMP_CODEC("mt6771-codec-stub",
				      "mt-soc-codec-deepbuffer-tx-dai")));

static struct snd_soc_dai_link mt6771_stub_dai_links[] = {
	{
		.name = "MultiMedia1",
		.stream_name = "MultiMedia1_PLayback",
		.playback_only = 1,
		SND_SOC_DAILINK_REG2(mm1_cpu, mm1_codec),
	},
	{
		.name = "MultiMedia2",
		.stream_name = "MultiMedia1_Capture",
		.capture_only = 1,
		SND_SOC_DAILINK_REG2(ul1_cpu, ul1_codec),
	},
	{
		.name = "DEEP_BUFFER_DL_OUTPUT",
		.stream_name = "Deep_Buffer_PLayback",
		.playback_only = 1,
		SND_SOC_DAILINK_REG2(db_cpu, db_codec),
	},
};

static struct snd_soc_card mt6771_stub_card = {
	.name = MT6771_STUB_CARD_NAME,
	.owner = THIS_MODULE,
	.dai_link = mt6771_stub_dai_links,
	.num_links = ARRAY_SIZE(mt6771_stub_dai_links),
};

static int mt6771_afe_stub_probe(struct platform_device *pdev)
{
	return devm_snd_soc_register_component(&pdev->dev,
					       &mt6771_afe_stub_component,
					       mt6771_afe_stub_dais,
					       ARRAY_SIZE(mt6771_afe_stub_dais));
}

static int mt6771_codec_stub_probe(struct platform_device *pdev)
{
	return devm_snd_soc_register_component(&pdev->dev,
					       &mt6771_codec_stub_component,
					       mt6771_codec_stub_dais,
					       ARRAY_SIZE(mt6771_codec_stub_dais));
}

static int mt6771_sound_stub_probe(struct platform_device *pdev)
{
	mt6771_stub_card.dev = &pdev->dev;
	return devm_snd_soc_register_card(&pdev->dev, &mt6771_stub_card);
}

static const struct of_device_id mt6771_afe_stub_of_match[] = {
	{ .compatible = "mediatek,mt6771-afe-stub" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6771_afe_stub_of_match);

static const struct of_device_id mt6771_codec_stub_of_match[] = {
	{ .compatible = "mediatek,mt6771-codec-stub" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6771_codec_stub_of_match);

static const struct of_device_id mt6771_sound_stub_of_match[] = {
	{ .compatible = "mediatek,mt6771-sound-stub" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6771_sound_stub_of_match);

static struct platform_driver mt6771_afe_stub_driver = {
	.probe = mt6771_afe_stub_probe,
	.driver = {
		.name = "mt6771-afe-stub",
		.of_match_table = mt6771_afe_stub_of_match,
	},
};

static struct platform_driver mt6771_codec_stub_driver = {
	.probe = mt6771_codec_stub_probe,
	.driver = {
		.name = "mt6771-codec-stub",
		.of_match_table = mt6771_codec_stub_of_match,
	},
};

static struct platform_driver mt6771_sound_stub_driver = {
	.probe = mt6771_sound_stub_probe,
	.driver = {
		.name = "mt6771-sound-stub",
		.of_match_table = mt6771_sound_stub_of_match,
	},
};

static int __init mt6771_audio_stub_init(void)
{
	int ret;

	ret = platform_driver_register(&mt6771_afe_stub_driver);
	if (ret)
		return ret;

	ret = platform_driver_register(&mt6771_codec_stub_driver);
	if (ret)
		goto err_codec;

	ret = platform_driver_register(&mt6771_sound_stub_driver);
	if (ret)
		goto err_sound;

	return 0;

err_sound:
	platform_driver_unregister(&mt6771_codec_stub_driver);
err_codec:
	platform_driver_unregister(&mt6771_afe_stub_driver);
	return ret;
}
module_init(mt6771_audio_stub_init);

static void __exit mt6771_audio_stub_exit(void)
{
	platform_driver_unregister(&mt6771_sound_stub_driver);
	platform_driver_unregister(&mt6771_codec_stub_driver);
	platform_driver_unregister(&mt6771_afe_stub_driver);
}
module_exit(mt6771_audio_stub_exit);

MODULE_DESCRIPTION("MT6771 ALSA SoC stub sound card (vendor audio HAL bring-up)");
MODULE_LICENSE("GPL");
