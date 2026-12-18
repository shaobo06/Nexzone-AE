/*
 * flash_cfg.h
TODO generate this file by using build script
 */

#ifndef FLASH_CFG_H_
#define FLASH_CFG_H_


#include "cfg_1TB_TH58TFG9DFK_sample.h"     /* support 1T toshiba*/
//#include "cfg_2TB_TH58TFG9DFK_sample.h"     /* support 2T toshiba*/
//#include "cfg_2TB_MCL95B_sample.h"             /* support 2TB_Micron_L95B */
//#include "cfg_2TB_MCL85A_sample.h"        /* support 2TB_Micron_L85A*/
//#include "cfg_1062GB_SKhynix_sample.h"

// channel mask
#define CHANNEL_MAX          0x10
#define CHANNEL_MASK_4       0x1111
#define CHANNEL_MASK_8       0x3333
#define CHANNEL_MASK_12      0x7777
#define CHANNEL_MASK_16      0xffff

#endif /* FLASH_CFG_H_ */