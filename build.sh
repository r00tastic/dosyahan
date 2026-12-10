#!/usr/bin/env bash
set -e
if [ -z "${PS5_PAYLOAD_SDK:-}" ]; then
  echo "PS5_PAYLOAD_SDK is not set (example: export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk)" >&2
  exit 1
fi
export PS5_PAYLOAD_SDK
make clean && make -j4 "$@"
