TEMPLATE = app
TARGET = tst_autoupdatechecker
CONFIG += console c++17 testcase
CONFIG -= app_bundle
QT += network gui testlib
DEFINES += VERSION_STR=\\\"6.8.1\\\"
SOURCES += $$PWD/tst_autoupdatechecker.cpp \
           $$PWD/../../app/backend/autoupdatechecker.cpp
HEADERS += $$PWD/../../app/backend/autoupdatechecker.h
