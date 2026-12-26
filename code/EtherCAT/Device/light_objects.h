#ifndef LIGHT_OBJECTS_H
#define LIGHT_OBJECTS_H
#include "light_app.h"

/* 清除本次邮箱会话的绑定、暂存参数和收发映像，并禁光。 */
void LightObjects_Reset(void);

/* 由 SSC 映射回调更新，仅供前台读写。实际输出状态见 Light_Feedback。 */
extern LightRx lightRxImage;
extern LightTx lightTxImage;
#endif
