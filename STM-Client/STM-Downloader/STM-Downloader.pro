TEMPLATE= app
CONFIG	+= console
CONFIG	-= app_bundle
CONFIG	-= qt
CONFIG	+= debug_and_release

INCLUDEPATH += ../../
INCLUDEPATH += ../../STM-QInfo2/

SOURCES += \
    STM-downloader.cpp \
    ../../StarLet.c \
    ../../STM-QInfo2/STM-QInfo.c

HEADERS += \
    ../../StarLet.h \
    ../../STM-QInfo2/STM-QInfo.h


CONFIG(debug, debug|release) {
	DEFINES		+= _DEBUG=1 __TRACE__=1

	LIBS		+= -lpthread -lssl -lcrypto -lboost_system -ltorrent-rasterbar -lrt
} else {
	DEFINES		+= _DEBUG=1 __TRACE__=1

	CONFIG		+= -static
	LIBS		+= -static -static-libgcc -lboost_system -ltorrent-rasterbar -lssl -lcrypto -lpthread -ldl -lrt
}
