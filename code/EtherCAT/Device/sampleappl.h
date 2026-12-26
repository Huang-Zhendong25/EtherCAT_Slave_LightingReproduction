#ifndef LIGHT_SSC_APPLICATION_H
#define LIGHT_SSC_APPLICATION_H
/* SSC 通过 SAMPLE_APPLICATION 钩子包含此文件。回调由 light_ssc.c 实现，
 * 对象字典只在 light_objects.c 定义一次，避免多个编译单元重复分配。 */
#include "objdef.h"
extern TOBJECT ApplicationObjDic[];

void APPL_Application(void);
void APPL_AckErrorInd(UINT16 transition);
UINT16 APPL_StartMailboxHandler(void);
UINT16 APPL_StopMailboxHandler(void);
UINT16 APPL_StartInputHandler(UINT16 *eventMask);
UINT16 APPL_StopInputHandler(void);
UINT16 APPL_StartOutputHandler(void);
UINT16 APPL_StopOutputHandler(void);
UINT16 APPL_GenerateMapping(UINT16 *inputBytes, UINT16 *outputBytes);
void APPL_InputMapping(UINT16 *data);
void APPL_OutputMapping(UINT16 *data);
#endif
