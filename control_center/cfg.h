#ifndef __CFG_H
#define __CFG_H

#define AUDIO_PORT_UP    5676   /* sound_app向control_center的这个端口上传音频 */
#define AUDIO_PORT_DOWN  5677   /* control_center向sound_app的这个端口下发音频 */
#define UI_PORT_UP    5678      /* GUI向control_center的这个端口上传UI信息 */
#define UI_PORT_DOWN  5679      /* control_center向GUI的这个端口下发UI信息 */


/* UUID 配置文件放在"当前工作目录/config/"下（相对路径）。
 * 由 run 脚本 cd 到安装目录后启动，故实际指向 <安装目录>/config/uuid.cfg。
 * 目录由 main() 启动时 mkdir("config") 创建。 */
#define CFG_FILE "config/uuid.cfg"

#endif