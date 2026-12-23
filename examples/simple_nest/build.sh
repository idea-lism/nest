#!/bin/sh
set -e
cd "$(dirname "$0")"

CC="${CC:-cc}"
CFLAGS="${CFLAGS:--std=c23 -O0 -g}"
NEST="${NEST:-../../build/debug/nest}"

$NEST c grammar.nest -p calc
$CC $CFLAGS main.c -o main
