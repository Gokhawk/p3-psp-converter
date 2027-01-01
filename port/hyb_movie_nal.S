/* persona4-psp port/video_nal.S (MIT): the access unit import pspsdk's stub library lacks */
#include "pspimport.s"
IMPORT_FUNC "sceMpeg", 0x11F95CF1, sceMpegGetAvcNalAu
