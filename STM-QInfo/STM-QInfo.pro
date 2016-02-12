TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG	+= debug_and_release


#CONFIG(debug, debug|release)	{
		DEFINES	+=_DEBUG=1 __TRACE__=1
#}


LIBS	+= -lpthread -lcrypto

INCLUDEPATH	+= ../

SOURCES += \
    ../StarLet.c \
    STM-QInfo.c \
    STM-QInfo-Svc.c

HEADERS += \
    ../StarLet.h \
    STM-QInfo.h


SYSLIB		= /usr/lib/x86_64-linux-gnu
USERLIB		= /usr/local/lib

CONFIG(debug, debug|release) {
	LIBS		+= -lpthread
} else {
	CONFIG		+= -static
	LIBS		+= -static -static-libgcc -pthread

	INCLUDEPATH += $$SYSLIB
	DEPENDPATH += $$SYSLIB

	#lcrypto
	LIBS += -L$$SYSLIB/ -lcrypto
	PRE_TARGETDEPS += $$SYSLIB/libcrypto.a

	#ldl
	LIBS += -L$$SYSLIB/ -ldl
	PRE_TARGETDEPS += $$SYSLIB/libdl.a
}
