# The test tree is intentionally opt-in.  The application and package builds
# do not enter it unless their qmake invocation explicitly adds CONFIG+=tests.
TEMPLATE = subdirs
CONFIG += ordered

contains(CONFIG, tests) {
    powerActions.file = $$PWD/power/poweractions.pro
    powerActionView.file = $$PWD/power/poweractionview.pro
    SUBDIRS += powerActions powerActionView
    launchWarning.file = $$PWD/backend/launchwarning.pro
    SUBDIRS += launchWarning
    SUBDIRS += vrr
    SUBDIRS += haptics
    SUBDIRS += steamcontroller
    SUBDIRS += pyrowave
    toleranceInput.file = $$PWD/input/tolerance.pro
    SUBDIRS += toleranceInput
    gamepadStickMerge.file = $$PWD/input/gamepadstickmerge.pro
    SUBDIRS += gamepadStickMerge
    calibrationHosts.file = $$PWD/qml/calibration-hosts.pro
    SUBDIRS += calibrationHosts
    # Nonary's controller-navigation test drives the console UI shell, which
    # Vibelight replaces with its own dashboard, so it is not built here.
} else {
    message(VRR tests are disabled; rerun qmake with CONFIG+=tests)
}
