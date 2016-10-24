TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += debug_and_release

INCLUDEPATH += ../../
INCLUDEPATH += ../../STM-QInfo/

SOURCES += \
    STM-downloader.cpp \
    ../../StarLet.c \
    ../../STM-QInfo/STM-QInfo.c

HEADERS += \
    ../../StarLet.h \
    ../../STM-QInfo/STM-QInfo.h

INCLUDEPATH += $$PWD/../../../../../usr/local/include
DEPENDPATH += $$PWD/../../../../../usr/local/include

CONFIG(debug, debug|release) {
	LIBS		+= -lpthread -lssl -lcrypto -lboost_system -ltorrent-rasterbar
} else {
	CONFIG		+= -static
	LIBS		+= -static -static-libgcc -pthread

	#INCLUDEPATH += $$PWD/../../../../../usr/lib/x86_64-linux-gnu
	#DEPENDPATH += $$PWD/../../../../../usr/lib/x86_64-linux-gnu

	#libTorrent
	LIBS += -L$$PWD/../../../../../../usr/local/lib/ -ltorrent-rasterbar
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/local/lib/libtorrent-rasterbar.a

	#Boost
	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lboost_system
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libboost_system.a

	#SSL
	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lssl
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libssl.a

	#lcrypto
	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lcrypto
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libcrypto.a

	#ldl
	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -ldl
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libdl.a
}

