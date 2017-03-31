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




#
#Essential for MIPSel
#

#INCLUDEPATH +=	/noxbit/mipsel/include/
#LIBS	+= -L/noxbit/mipsel/lib/
#QMAKE_CXXFLAGS += -std=c++11 -std=gnu++11
#QMAKE_CXXFLAGS	+= -mips32

LIBS		+= -pthread
#LIBS		+= -static -static-libgcc -ltorrent -lboost_system  -lssl -lcrypto -ldl

LIBS		+= -static -static-libgcc -ltorrent-rasterbar -lboost_system  -lssl -lcrypto -ldl


CONFIG(debug, debug|release) {
	DEFINES		+= _DEBUG=1 __TRACE__=1
	CONFIG		+= -static

} else {
	DEFINES		+= _DEBUG=1 __TRACE__=1
	CONFIG		+= -static
}
