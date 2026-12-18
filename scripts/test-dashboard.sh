#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
qmake_command=${1:-qmake6}
qt_bin=$("$qmake_command" -query QT_INSTALL_BINS)
export QT_QPA_PLATFORM=offscreen
export QT_QUICK_BACKEND=software
export QT_QUICK_CONTROLS_STYLE=Basic

# Use VibeLight's dashboard and stub services. The console mocks target Nonary.
for suite in tst_launch tst_host2fa tst_hostprofile tst_settingsworkspace tst_pairing tst_bottleneck; do
    "$qt_bin/qmltestrunner" -input "tests/qml/$suite.qml" -import tests/qml/stubs
done
