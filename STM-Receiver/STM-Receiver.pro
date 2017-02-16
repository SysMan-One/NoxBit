TEMPLATE	= app
CONFIG	+= console
CONFIG	-= app_bundle
CONFIG	+= debug_and_release
CONFIG	+= static

CONFIG(debug, debug|release) {
	DEFINES	+=_DEBUG=1 __TRACE__=1
} else {
	# LIBS	+= -static -static-libgcc
}

#	-L/usr/lib/ffmpeg/libavdevice.a     \
#	-L/usr/lib/ffmpeg/libavfilter.a     \
#	-L/usr/lib/ffmpeg/libswresample.a   \
#	-L/usr/lib/ffmpeg/libswscale.a      \

FFMPEG_LIBS =	-L/usr/lib/ffmpeg/libavformat     \
		-L/usr/lib/ffmpeg/libavcodec     \
		-L/usr/lib/ffmpeg/libavutil


LIBS		+= $$FFMPEG_LIBS

LIBS		+= -lpthread -lcrypto
#LIBS		+= -lavutil -lavformat -lavcodec -lz -lavutil -lm
LIBS		+= -lavformat -lavcodec -lavutil
LIBS		+= $$FFMPEG_LIBS

INCLUDEPATH	+= ../
INCLUDEPATH	+= ../STM-QInfo2/

SOURCES += \
    STM-Receiver.c \
     ../StarLet.c \
	../STM-QInfo2/STM-QInfo.c

HEADERS += \
    ../ssdef.h \
    ../StarLet.h \
	../STM-QInfo2/STM-QInfo.h \
    ../MPEGDEFS.H
