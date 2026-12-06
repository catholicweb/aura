#!/usr/bin/env bash
# Host unit tests for the pure-C parts (no ESP-IDF needed): test/host/run.sh
set -euo pipefail
cd "$(dirname "$0")"
gcc -Wall -Wextra -Werror -I stubs -I ../../main ../../main/auracast_adv.c test_auracast_adv.c -o /tmp/test_auracast_adv
/tmp/test_auracast_adv
