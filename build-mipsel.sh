#!/bin/bash 

#
#
#


INCS="-I ./ -I /home/arl/Downloads/boost_1_59_0 -I /home/arl/Downloads/libtorrent-rasterbar-1.0.6/include"
#INCS+="-I /home/arl/Downloads/boost_1_59_0"
#INCS+="-I /home/arl/Downloads/libtorrent-rasterbar-1.0.6/include"
EXES="./MIPSel-bin"

CC="/usr/bin/./mipsel-linux-gnu-gcc"
CPP="/usr/bin/./mipsel-linux-gnu-g++"

#LINK="-lpthread -lrt /home/arl/Downloads/boost_1_59_0/stage/lib/-lboost-system /home/arl/Downloads/libtorrent-rasterbar-1.0.6/src/.libs/libtorrent-rasterbar.a -static"
LINK="-pthread -lrt /home/arl/Downloads/boost_1_59_0/stage/lib/libboost_system.a /home/arl/Downloads/libtorrent-rasterbar-1.0.6/src/.libs/libtorrent-rasterbar.a -static"

makeexe	()
{

	echo	"-------------------------------------------------------"
	echo  "$1" "$2" "$INCS" "$LINK"


	$1 $2 $INCS $LINK
}


	makeexe	$CC "./STM-Client/STM-Agent/STM-agent.c ./StarLet.c -o $EXES/STM-Agent"
	makeexe $CPP "./STM-Client/STM-Hypervisor/STM-hypervisor.cpp ./StarLet.c -o $EXES/STM-Hypervisor"
	makeexe $CPP "./STM-Client/STM-Downloader/STM-downloader.cpp ./StarLet.c ./STM-RPC/STM_Reqs_clnt.c ./STM-RPC/STM_Reqs_xdr.c -o $EXES/STM-Downloader"

