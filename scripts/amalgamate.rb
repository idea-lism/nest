#!/usr/bin/env ruby

require 'fileutils'

# scripts/amalgamate.rb — amalgamate C source files
# Usage: ruby scripts/amalgamate.rb [-s] [-i include_dir]... input1.c [input2.c ...] output.c
#
# Reads input files line by line, removes all #pragma once,
# and recursively inlines #include "xxx.h" from include dirs, each one once: so keep them out of #ifdef.
#
# -s: the result is pasted into another source file.
#     Functions declared in the headers become static, and so do their definitions.
#     `_name` functions of foo.c become `_foo_name`, since files may use the same names.

$is_static = !ARGV.delete("-s").nil?
include_dirs = []
inputs = []

args = ARGV.dup
while (arg = args.shift)
  if arg == "-i"
    include_dirs << args.shift
  else
    inputs << arg
  end
end

output = inputs.pop

if inputs.empty? || output.nil?
  abort "usage: amalgamate.rb [-s] [-i dir]... input1 [input2 ...] output"
end

PROTOTYPE = /^(?!typedef|static|extern)(?=\w[\w\s*]*\()/

$included = {}
$include_dirs = include_dirs

def find_header(name)
  $include_dirs.map { |dir| File.join(dir, name) }.find { |path| File.exist?(path) }
end

def read(path)
  text = File.read(path)
  return text unless $is_static
  return text.gsub(PROTOTYPE, "static ") if path.end_with?(".h")
  names = text.scan(/^static [^;=]*?\b_(\w+)\(/).flatten.uniq
  return text if names.empty?
  text.gsub(/\b_(#{names.join('|')})\b/) { "_#{File.basename(path, '.c')}_#{$1}" }
end

def process_file(path)
  read(path).lines.flat_map do |line|
    case line
    when /^#pragma once/
      [] # the includer has its own
    when /^#include\s+"([^"]+)"/
      header_name = $1
      header_path = find_header(header_name)
      if header_path.nil?
        [line] # not found in include dirs, keep as-is
      elsif $included[header_name]
        []
      else
        $included[header_name] = true
        process_file(header_path)
      end
    else
      [line]
    end
  end
end

FileUtils.mkdir_p(File.dirname(output))
File.write(output, inputs.flat_map { |input| process_file(input) }.join)
