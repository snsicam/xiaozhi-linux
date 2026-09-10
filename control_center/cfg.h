#ifndef __CFG_H
#define __CFG_H

#define AUDIO_PORT_UP    5676   /* sound_app向control_center的这个端口上传音频 */
#define AUDIO_PORT_DOWN  5677   /* control_center向sound_app的这个端口下发音频 */
#define UI_PORT_UP    5678      /* GUI向control_center的这个端口上传UI信息 */
#define UI_PORT_DOWN  5679      /* control_center向GUI的这个端口下发UI信息 */


/* RV1106: /etc 可能不可写或重刷丢失，UUID 存到可持久化的 /userdata 下。
 * 目录由 main() 启动时创建。 */
#define CFG_FILE "/userdata/xiaozhi-linux/uuid.cfg"

#endif