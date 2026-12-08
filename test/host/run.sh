#!/usr/bin/env bash
# Host unit tests for the pure-C parts (no ESP-IDF needed): test/host/run.sh
set -euo pipefail
cd "$(dirname "$0")"
gcc -Wall -Wextra -Werror -I stubs -I ../../main ../../main/auracast_adv.c test_auracast_adv.c -o /tmp/test_auracast_adv
/tmp/test_auracast_adv
gcc -Wall -Wextra -Werror -I stubs -I ../../main ../../main/auracast_adv.c ../../main/auracast_parse.c test_auracast_parse.c -o /tmp/test_auracast_parse
/tmp/test_auracast_parse
gcc -Wall -Wextra -Werror -I stubs -I ../../main ../../main/cfg_json.c ../../main/big_profile.c test_cfg_json.c -o /tmp/test_cfg_json
/tmp/test_cfg_json
