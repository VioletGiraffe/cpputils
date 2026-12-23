HEADERS += \
	$$PWD/appimage.hpp \
	$$PWD/commandlink.hpp \
	$$PWD/processfilepath.hpp \
	$$PWD/consoleapplicationexithandler.h \
	$$PWD/timing.h \
	$$PWD/win_utils.hpp \
	$$PWD/shellcontextmenu.hpp \
	$$PWD/shellextension.hpp \
	$$PWD/shellidlist.hpp \
	$$PWD/shellwords.hpp \
	$$PWD/systemthumbnail.hpp \
	$$PWD/primaryinstancechannel.hpp \
	$$PWD/storagespeed.hpp \
	$$PWD/cpuinfo.hpp \
	$$PWD/memoryinfo.hpp

SOURCES += \
	$$PWD/appimage.cpp \
	$$PWD/processfilepath.cpp \
	$$PWD/consoleapplicationexithandler.cpp \
	$$PWD/timing.cpp \
	$$PWD/storagespeed.cpp \
	$$PWD/cpuinfo.cpp \
	$$PWD/memoryinfo.cpp \
	$$PWD/shellwords.cpp

win*{
	SOURCES += \
		$$PWD/win_utils.cpp \
		$$PWD/shellcontextmenu.cpp \
		$$PWD/shellextension.cpp \
		$$PWD/shellidlist.cpp \
		$$PWD/systemthumbnail_win.cpp \
		$$PWD/primaryinstancechannel.cpp
}

mac*|linux*|freebsd {
	SOURCES += $$PWD/commandlink.cpp
}

mac*{
	HEADERS += $$PWD/commandlink_mac.hpp

	OBJECTIVE_SOURCES += \
		$$PWD/commandlink_mac.mm \
		$$PWD/systemthumbnail_mac.mm
}
