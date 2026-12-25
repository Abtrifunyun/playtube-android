#!/bin/bash
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends \
  build-essential autoconf automake libtool pkg-config ninja-build meson nasm \
  unzip gperf gettext autopoint perl wget git ca-certificates \
  python3-jinja2 python3-jsonschema python3-setuptools
