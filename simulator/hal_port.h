/* 平台接口的编译期参数（hal/hal.h 包含它）。桌面上不用安排数据的位置，屏幕可能比画面大。
 * 默认游戏与系统静态链接（gw 编译的桌面程序）；交叉编译成 Linux 程序、从游戏包加载代码时
 * （tests/aarch64），在编译选项里把 HAL_STATIC_GAME 定义成 0、HAL_PROFILE 定义成本机的架构档案。 */
#ifndef GW_HOST_HAL_PORT_H
#define GW_HOST_HAL_PORT_H

#define HAL_BULK_BSS
#ifndef HAL_STATIC_GAME
#define HAL_STATIC_GAME 1
#endif
#ifndef HAL_PROFILE
#define HAL_PROFILE GW_PROFILE_ANY
#endif
#define HAL_SCALED_SCREEN 1
#define HAL_WIFI 1 /* 启动器的 --wifi 用一份模拟的 Wi-Fi 画设置页（launcher.c） */

#endif
