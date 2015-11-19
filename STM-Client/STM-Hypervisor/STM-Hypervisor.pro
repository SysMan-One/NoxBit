TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += debug_and_release

SOURCES += \
    STM-Hypervisor.cpp \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h


INCLUDEPATH += ../../

CONFIG (debug, debug|release) {
	LIBS += -lpthread
}
else {
	CONFIG += -static
	LIBS += -static -static-libgcc -pthread
}
