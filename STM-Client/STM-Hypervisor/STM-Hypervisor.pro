TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += debug_and_release

SOURCES += \
    STM-Hypervisor.cpp \
    ../../StarLet.c \
    ../../STM-QInfo/STM-QInfo.c

HEADERS += \
    ../../StarLet.h \
    ../../STM-QInfo/STM-QInfo.h


INCLUDEPATH += ../../
INCLUDEPATH += ../../STM-QInfo/


CONFIG (debug, debug|release) {
	LIBS += -lpthread -lssl -lcrypto
}
else {
	CONFIG += -static
	LIBS += -static -static-libgcc -pthread

	#SSL
	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lssl
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libssl.a

	#lcrypto
	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lcrypto
	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libcrypto.a
}
