#ifndef __CFG_H
#define __CFG_H

#define AUDIO_PORT_UP    5676   /* sound_app向control_center的这个端口上传音频 */
#define AUDIO_PORT_DOWN  5677   /* control_center向sound_app的这个端口下发音频 */
#define UI_PORT_UP    5678      /* GUI向control_center的这个端口上传UI信息 */
#define UI_PORT_DOWN  5679      /* control_center向GUI的这个端口下发UI信息 */

/* ---------------------------------------------------------------------------
 * RV1106 音频适配
 * 原实现写死 "default" + 16000Hz + 2ch，在 RV1106 上不可用：
 *   - 本板 default 被 ALSA 插件(dmix)接管，配合 PortAudio 报 128 声道/44100Hz，实测无声
 *   - 板载 acodec 硬件只跑 48000Hz
 *   - 采集必须为 1 声道：板载单端驻极体麦只有左路有信号，
 *     2 声道采集时 ch1 恒为满量程饱和，会把噪声混进单声道
 * ------------------------------------------------------------------------- */
/* Opus 编解码采样率：必须与服务端 hello 返回的 audio_params.sample_rate 一致。
 * 实测服务端返回 24000（上游代码写死 16000，会导致变调/无声）。 */
#define OPUS_SAMPLE_RATE 24000

/* 设备用 plughw 而不是 hw：
 * RV1106 acodec 采集不接受 1 声道（hw:0,0 + 1ch 直接 EINVAL:
 * "Failed to set parameters: Invalid argument"），plughw 由 ALSA 插件完成声道/格式转换。 */
#define CAPTURE_DEVICE   "plughw:0,0"
#define CAPTURE_RATE     48000
#define CAPTURE_CHANNELS 1

/* 播放用 hw:0,0 而不是 plughw：播放是 48000/2ch 原生格式，无需 plughw 用户态
 * 路由插件，可显著降低 CPU。open_play() 内已做失败自动回退 plughw:0,0。
 * （采集仍是 plughw，因为板载 acodec 1ch 在 hw 下直接 EINVAL） */
#define PLAYBACK_DEVICE   "hw:0,0"
#define PLAYBACK_RATE     48000
#define PLAYBACK_CHANNELS 2

#endif