TEMPLATE = app
CONFIG	+= console
CONFIG	-= app_bundle
CONFIG	-= qt
CONFIG	+= debug_and_release


#
#Essential for MIPSel
#
#INCLUDEPATH +=	/noxbit/mipsel/include/
#LIBS	+= -L/noxbit/mipsel/lib/

if (linux-aarch64-g++):{
	message(Building ARM64/AArch64 )
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/aarch64/lib/
	INCLUDEPATH	+= /noxbit/aarch64/include/
	DEFINES		+= __ARCH__NAME__=\\\"ARM64\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STMR\\\"
}
if (linux-arm-gnueabihf-g++):{
	message(Building ARM(hf) )
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/armhf/lib/
	INCLUDEPATH	+= /noxbit/armhf/include/
	DEFINES		+= __ARCH__NAME__=\\\"ARMhf\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STMH\\\"
}
if (linux-arm-gnueabi-g++):{
	message(Building ARM(el) )
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/armel/lib/
	INCLUDEPATH	+= /noxbit/armel/include
	DEFINES		+= __ARCH__NAME__=\\\"ARMel\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STML\\\"
}
if (linux-mipsel-g++):{
	message(Building MIPS(el)/32 )
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/mipsel/lib/
	INCLUDEPATH	+= /noxbit/mipsel/include/
	DEFINES		+= __ARCH__NAME__=\\\"MIPSel\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STMM\\\"
}
if (linux-g++-32):{
	message(Building x86/32 bit )
	QMAKE_CFLAGS	= -m32
	QMAKE_CXXFLAGS	= -m32
	QMAKE_LFLAGS	= -m32
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/i386/lib/
	INCLUDEPATH	+= /noxbit/i386/include/
	DEFINES		+= __ARCH__NAME__=\\\"i386\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STM3\\\"
}
if (linux-g++-64):{
	message(Building x86/64 bit )
	QMAKE_CFLAGS	= -m64
	QMAKE_CXXFLAGS	= -m64
	QMAKE_LFLAGS	= -m64
	DEFINES		+= __ARCH__NAME__=\\\"x86_64\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STMU\\\"
}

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

CONFIG (debug, debug|release) {
	DEFINES	+=_DEBUG=1 __TRACE__=1
	CONFIG	+= -static
	LIBS	+= -static -static-libgcc -lssl -lcrypto
	LIBS	+= -ldl

} else	{
	DEFINES	+=_DEBUG=1 __TRACE__=1

	CONFIG	+= -static
	LIBS	+= -static -static-libgcc -lssl -lcrypto
	LIBS	+= -ldl

	#SSL
#	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lssl
#	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libssl.a

	#lcrypto
#	LIBS += -L$$PWD/../../../../../../usr/lib/x86_64-linux-gnu/ -lcrypto
#	PRE_TARGETDEPS += $$PWD/../../../../../../usr/lib/x86_64-linux-gnu/libcrypto.a
}
