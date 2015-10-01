TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-downloader.cpp \
    ../../StarLet.c \
    ../../STM-RPC/STM_Reqs_clnt.c \
    ../../STM-RPC/STM_Reqs_xdr.c

HEADERS += \
    ../../StarLet.h \
    ../../STM-defines.h \
    ../../STM-RPC/STM_Reqs.h

win32:CONFIG(release, debug|release): LIBS += -L$$PWD/../../../../../usr/local/lib/release/ -ltorrent-rasterbar
else:win32:CONFIG(debug, debug|release): LIBS += -L$$PWD/../../../../../usr/local/lib/debug/ -ltorrent-rasterbar
else:unix: LIBS += -L$$PWD/../../../../../usr/local/lib/ -ltorrent-rasterbar

INCLUDEPATH += $$PWD/../../../../../usr/local/include
DEPENDPATH += $$PWD/../../../../../usr/local/include

LIBS += -lboost_system
LIBS += -lpthread

INCLUDEPATH += /media/sf_Works/Demos/Streaming-System
