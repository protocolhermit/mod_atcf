#!/bin/bash
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
BASE=/tmp/atcf_fs
CONF="${1:-$DIR/conf}"
mkdir -p $BASE/log $BASE/db $BASE/run
exec /usr/local/freeswitch/bin/freeswitch -nc -nonat \
  -conf "$CONF" -log $BASE/log -db $BASE/db -run $BASE/run
