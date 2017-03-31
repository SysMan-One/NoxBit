TEMPLATE = app
CONFIG	+= console
CONFIG	-= app_bundle
CONFIG	-= qt
CONFIG	+= debug_and_release

SOURCES += \
    ../../StarLet.c \
    ../../STM-QInfo2/STM-QInfo.c \
    STM-Hypervisor.c

HEADERS += \
    ../../StarLet.h \
    ../../STM-QInfo2/STM-QInfo.h


INCLUDEPATH += ../../
INCLUDEPATH += ../../STM-QInfo2/

LIBS	+= -pthread

#
#Essential for MIPSel
#
INCLUDEPATH +=	/noxbit/mipsel/include/
LIBS	+= -L/noxbit/mipsel/lib/


CONFIG (debug, debug|release) {
	DEFINES	+=_DEBUG=1 __TRACE__=1
	LIBS	+= -lssl -lcrypto
} else	{
	DEFINES	+=_DEBUG=1 __TRACE__=1

	CONFIG	+= -static
	LIBS	+= -static -static-libgcc -lssl -lcrypto -ldl

	#SSL
#	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lssl
#	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libssl.a

	#lcrypto
#	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lcrypto
#	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libcrypto.a
}
