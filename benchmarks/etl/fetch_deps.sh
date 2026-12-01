#!/bin/sh
# Fetch the pinned trees if they are missing. Does not overwrite an existing checkout.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
mkdir -p "$root/third_party"
etl_tag=20.49.0
etl_stable=7d604f2e4f7fa79ff49bf675c089656943f9171b
etl_tip=831a9a28699838cef7a5e262779dcfca4bee871c
memkit_pin=9318690cb0639c6c6d8485984c08a807f05b8af6

if [ ! -d "$root/third_party/etl-$etl_tag/.git" ]; then
    git clone --depth 1 --branch "$etl_tag" https://github.com/ETLCPP/etl.git "$root/third_party/etl-$etl_tag"
fi
if [ ! -d "$root/third_party/etl-master/.git" ]; then
    git clone --depth 1 --branch master https://github.com/ETLCPP/etl.git "$root/third_party/etl-master"
fi

echo "memkit expected $memkit_pin"
git -C "$root" rev-parse HEAD
echo "etl $etl_tag expected $etl_stable"
git -C "$root/third_party/etl-$etl_tag" rev-parse HEAD
echo "etl master expected $etl_tip"
git -C "$root/third_party/etl-master" rev-parse HEAD
