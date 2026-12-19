HEADERS += \
    $$PWD/call_and_wait.h \
    $$PWD/cbackgroundtask.h \
    $$PWD/cconsumerblockingqueue.h \
    $$PWD/cexecutionqueue.h \
    $$PWD/cperiodicexecutionthread.h \
    $$PWD/creusableobjectpool.h \
    $$PWD/cthreadpool.h \
    $$PWD/cinterruptablethread.h \
    $$PWD/thread_helpers.h

SOURCES += \
    $$PWD/cperiodicexecutionthread.cpp \
    $$PWD/cthreadpool.cpp \
    $$PWD/cinterruptablethread.cpp \
    $$PWD/thread_helpers.cpp

freebsd {
    LIBS += -lpthread
}