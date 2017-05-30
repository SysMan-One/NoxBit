TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG	+= debug_and_release
CONFIG	-= qt

LIBS	+= -lpthread -lrt -lcrypto #-lmysqlclient

INCLUDEPATH	+= ../
INCLUDEPATH	+= /opt/local/mysql/include/

SOURCES += \
    ../StarLet.c \
	STM-QInfo.c \
	STM-QInfo-Svc.c \
	STM-QInfo-DB.c

HEADERS += \
    ../StarLet.h \
	STM-QInfo.h

SYSLIB		= /usr/lib/x86_64-linux-gnu
USERLIB		+=/opt/local/mysql/lib

CONFIG(debug, debug|release) {
	LIBS		+= -pthread -lrt $$USERLIB/libmysqlclient_r.a -lip4tc -ldl
	DEFINES		+=_DEBUG=1 __TRACE__=1 MYSQL_DEBUG=1
} else {
	#CONFIG		+= -static
	#LIBS		+= -static -static-libgcc -pthread $$USERLIB/libmysqlclient_r.a -ldl
	LIBS		+= -static -static-libgcc -pthread -lrt $$USERLIB/libmysqlclient_r.a -lip4tc -ldl

#	INCLUDEPATH += $$SYSLIB
#	DEPENDPATH += $$SYSLIB

	#lcrypto
#	LIBS += -L$$SYSLIB/ -lcrypto
#	PRE_TARGETDEPS += $$SYSLIB/libcrypto.a

	#ldl
#	LIBS += -L$$SYSLIB/ -ldl
#	PRE_TARGETDEPS += $$SYSLIB/libdl.a
}
