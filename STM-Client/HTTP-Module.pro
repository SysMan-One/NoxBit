TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-hypervisor.cpp \
    STM-agent.cpp \
    STM-downloader.cpp

HEADERS += \
    STM-defines.h


LIBS += -lpthread

