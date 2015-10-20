TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += debug_and_release

SOURCES += \
    STM-agent.c \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h

INCLUDEPATH += ../../

CONFIG (debug, debug|release) {
	LIBS += -lpthread -lrt
}
else {
	CONFIG += -static
	LIBS += -static -static-libgcc -pthread -lrt
}
