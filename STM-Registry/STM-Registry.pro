TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

CONFIG(release, debug|release)	{
		LIBS	+= -static -static-libgcc
}


INCLUDEPATH	+= ../

SOURCES += \
    ../StarLet.c \
    STM-Registry.c \
    STM_Reqs_xdr.c

HEADERS += \
    ../StarLet.h \
    STM_Reqs.h

OTHER_FILES += \
    STM_Reqs.X

