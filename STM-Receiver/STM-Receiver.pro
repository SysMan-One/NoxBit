TEMPLATE = app
CONFIG	+= console
CONFIG	-= app_bundle
CONFIG	+= debug_and_release
CONFIG	-= qt
CONFIG	+= static

LIBS		+= -pthread -lrt -lcrypto


CONFIG(debug, debug|release) {
        DEFINES	+=_DEBUG=1 __TRACE__=1
        LIBS	+= -static -static-libgcc
} else {
        DEFINES	+=_DEBUG=1 __TRACE__=1
        LIBS	+= -static -static-libgcc
}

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
