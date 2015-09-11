TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

INCLUDEPATH	+= ../

SOURCES += \
    STM-Pusher.cpp\
    ../StarLet.c

HEADERS += \
    ../StarLet.h

LIBS += -lpthread -lboost_system

win32:CONFIG(release, debug|release): LIBS += -L$$PWD/../../../../../usr/local/lib/release/ -ltorrent-rasterbar
else:win32:CONFIG(debug, debug|release): LIBS += -L$$PWD/../../../../../usr/local/lib/debug/ -ltorrent-rasterbar
else:unix: LIBS += -L$$PWD/../../../../../usr/local/lib/ -ltorrent-rasterbar

INCLUDEPATH += $$PWD/../../../../../usr/local/include
DEPENDPATH += $$PWD/../../../../../usr/local/include
