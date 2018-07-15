TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG	+= debug_and_release
CONFIG	-= qt
CONFIG	+= static

SYSLIB		= /usr/lib/x86_64-linux-gnu
#USERLIB		+=/opt/local/mysql/lib/
USERLIB		+=/usr/local/mysql/lib/
#LIBS += -L$$SYSLIB/ -lcrypto

LIBS	+= -lpthread -lrt -lcrypto #-lmysqlclient

INCLUDEPATH	+= ../
INCLUDEPATH	+= /usr/local/mysql/include/

SOURCES += \
    ../StarLet.c \
        STM-QInfo.c \
        STM-QInfo-Svc.c \
        STM-QInfo-DB.c

HEADERS += \
    ../StarLet.h \
        STM-QInfo.h






if (linux-aarch64-g++):{
        message(Building ARM64/AArch64 )
        DEFINES		+= __ARCH__NAME__=\\\"ARM64\\\"
}
if (linux-arm-gnueabihf-g++):{
        message(Building ARM(hf) )
        DEFINES		+= __ARCH__NAME__=\\\"ARMhf\\\"
}
if (linux-arm-gnueabi-g++):{
        message(Building ARM(el) )
        DEFINES		+= __ARCH__NAME__=\\\"ARMel\\\"
}
if (linux-mipsel-g++):{
        message(Building MIPS(el)/32 )
        DEFINES		+= __ARCH__NAME__=\\\"MIPSel\\\"
}
if (linux-g++-32):{
        message(Building x86/32 bit )
        DEFINES		+= __ARCH__NAME__=\\\"i386\\\"
}
if (linux-g++-64):{
        message(Building x86/64 bit )
        DEFINES		+= __ARCH__NAME__=\\\"x86_64\\\"
}





CONFIG(debug, debug|release) {
        #ifdef	__IPTABLES$ENABLE
        #LIBS		+= -pthread -lrt $$USERLIB/libmysqlclient_r.a -lip4tc -ldl

        #LIBS		+= -static -static-libgcc -pthread -lrt
        LIBS		+= $$USERLIB/libmysqlclient.a
        LIBS		+= -ldl
        DEFINES		+=_DEBUG=1 __TRACE__=1 MYSQL_DEBUG=1
} else {
        #CONFIG		+= -static
        LIBS		+= $$USERLIB/libmysqlclient.a
        LIBS		+= -ldl

        #ifdef	__IPTABLES$ENABLE
        #LIBS		+= -static -static-libgcc -pthread -lrt $$USERLIB/libmysqlclient_r.a -lip4tc -ldl

#	INCLUDEPATH += $$SYSLIB
#	DEPENDPATH += $$SYSLIB

        #lcrypto
#        LIBS += -L$$SYSLIB/ -lcrypto
#        PRE_TARGETDEPS += $$SYSLIB/libcrypto.a

        #ldl
#	LIBS += -L$$SYSLIB/ -ldl
#	PRE_TARGETDEPS += $$SYSLIB/libdl.a
}
