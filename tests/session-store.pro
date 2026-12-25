QT += core testlib
CONFIG += console testcase c++17 release
CONFIG -= app_bundle debug_and_release
win32: CONFIG -= depend_includepath
TARGET = session-store-test

INCLUDEPATH += ../src/services
SOURCES += session-store.test.cpp ../src/services/SessionStore.cpp
HEADERS += ../src/services/SessionStore.h
win32: LIBS += -lcrypt32
