# benchmark/spec.md
# Usage: ruby benchmark/run.rb
# Needs build/release/nest. Prints markdown, and writes it to benchmark/results/report.md.

require 'csv'
require 'fileutils'
require 'json'
require 'open3'

ROOT = __dir__
NEST = File.expand_path("../build/release/nest", ROOT)
VENDOR = "#{ROOT}/vendor"
BUILD = "#{ROOT}/build"
CC = [*(ENV["CC"] || "cc").split, "-O2", "-std=c23", "-w"]

PACKCC_VERSION = "v3.1.0"
TREE_SITTER_VERSION = "v0.27.3"
TREE_SITTER_JSON_VERSION = "v0.24.8"
TREE_SITTER_KOTLIN_VERSION = "v1.1.0"

TREE_SITTER = "#{VENDOR}/tree-sitter"
NEST_GRAMMARS = {
  "calc" => "#{ROOT}/grammars/calc.nest",
  "json" => "#{ROOT}/grammars/json.nest",
  "kotlin" => File.expand_path("../test/examples/kotlin/grammar.nest", ROOT),
  "bootstrap" => File.expand_path("../specs/bootstrap.nest", ROOT)
}
TREE_SITTER_GRAMMARS = {
  "calc" => "#{ROOT}/grammars/calc.js",
  "json" => "#{VENDOR}/tree-sitter-json/grammar.js",
  "kotlin" => "#{VENDOR}/tree-sitter-kotlin/grammar.js"
}
TREE_SITTER_SCANNERS = { "kotlin" => "#{VENDOR}/tree-sitter-kotlin/src/scanner.c" }
INPUTS = %w[calc.txt json.json kotlin.kt].to_h { |file| [File.basename(file, ".*"), "#{ROOT}/inputs/compare/#{file}"] }

def run(*cmd, chdir: ROOT)
  out, err, status = Open3.capture3(*cmd, chdir: chdir)
  abort "#{cmd.join(' ')}\n#{out}#{err}" unless status.success?
  out
end

# Milliseconds, the median of 3
def time_ms(*cmd, chdir:)
  times = Array.new(3) do
    start = Process.clock_gettime(Process::CLOCK_MONOTONIC)
    run(*cmd, chdir: chdir)
    (Process.clock_gettime(Process::CLOCK_MONOTONIC) - start) * 1000
  end
  times.sort[1]
end

# --- Competitors ---

def clone(repo, version)
  dir = "#{VENDOR}/#{File.basename(repo)}"
  run "git", "clone", "-q", "--depth", "1", "--branch", version, "https://github.com/#{repo}.git", dir unless Dir.exist?(dir)
end

def setup
  FileUtils.mkdir_p VENDOR
  clone "arithy/packcc", PACKCC_VERSION
  clone "tree-sitter/tree-sitter", TREE_SITTER_VERSION
  clone "tree-sitter/tree-sitter-json", TREE_SITTER_JSON_VERSION
  clone "tree-sitter-grammars/tree-sitter-kotlin", TREE_SITTER_KOTLIN_VERSION
  run(*CC, "#{VENDOR}/packcc/src/packcc.c", "-o", "#{VENDOR}/packcc/packcc") unless File.exist?("#{VENDOR}/packcc/packcc")
  # as its own build does, once: the library is not part of the build time
  run(*CC, "-I#{TREE_SITTER}/lib/include", "-I#{TREE_SITTER}/lib/src", "-c", "#{TREE_SITTER}/lib/src/lib.c", "-o", "#{VENDOR}/tree-sitter.o")
  cli = "#{VENDOR}/tree-sitter-cli"
  return if File.exist?("#{cli}/tree-sitter")

  FileUtils.mkdir_p cli
  os = RUBY_PLATFORM.include?("darwin") ? "macos" : "linux"
  arch = RUBY_PLATFORM =~ /arm64|aarch64/ ? "arm64" : "x64"
  url = "https://github.com/tree-sitter/tree-sitter/releases/download/#{TREE_SITTER_VERSION}/tree-sitter-cli-#{os}-#{arch}.zip"
  run "curl", "-sfL", "-o", "cli.zip", url, chdir: cli
  run "unzip", "-qo", "cli.zip", chdir: cli
end

PARSE_SOURCES = %w[parse aut re re_ir symtab bitset darray ustr ustr_neon ustr_avx xmalloc].map { |name| File.expand_path("../src/#{name}.c", ROOT) }

# --- Build a parser. Each returns [generate command, compile command] ---

# `main` of kotlin.peg expects the default prefix. It isn't called.
PACKCC_MAIN = %w[context_t create parse destroy].map { |name| "-Dpcc_#{name}=LANG(#{name})" }

BUILDERS = {
  "nest" => ->(grammar) {
    [[NEST, "c", NEST_GRAMMARS[grammar], "-p", "bench_lang"],
     [*CC, "-I.", '-DHEADER="bench_lang.h"', "#{ROOT}/runners/nest.c", "-o", "runner"]]
  },
  "PackCC" => ->(grammar) {
    [["#{VENDOR}/packcc/packcc", "-o", "parser", "#{ROOT}/grammars/#{grammar}.peg"],
     [*CC, "-I.", '-DPARSER="parser.c"', "-DLANG(name)=#{grammar}_##name", *PACKCC_MAIN, "#{ROOT}/runners/packcc.c", "-o", "runner"]]
  },
  "tree-sitter" => ->(grammar) {
    [["#{VENDOR}/tree-sitter-cli/tree-sitter", "generate", "--js-runtime", "native", "-o", "src", TREE_SITTER_GRAMMARS[grammar]],
     [*CC, "-I#{TREE_SITTER}/lib/include", "-Isrc", "-DLANG=tree_sitter_#{grammar}", "#{ROOT}/runners/tree_sitter.c",
      "src/parser.c", *TREE_SITTER_SCANNERS[grammar], "#{VENDOR}/tree-sitter.o", "-o", "runner"]]
  }
}

Parser = Struct.new(:path, :generate_ms, :compile_ms)
Result = Struct.new(:parse_us, :memory_kb, :edit_us)

def build(name, grammar)
  dir = "#{BUILD}/#{name}/#{grammar}"
  FileUtils.rm_rf dir
  FileUtils.mkdir_p dir
  generate, compile = BUILDERS[name].(grammar)
  Parser.new("#{dir}/runner", time_ms(*generate, chdir: dir), time_ms(*compile, chdir: dir))
end

# nest's own syntax: the parser generated from bootstrap.nest, and src/parse.c. Returns the paths of their runners.
def build_nest_parsers
  dir = "#{BUILD}/bootstrap"
  FileUtils.mkdir_p dir
  run NEST, "c", NEST_GRAMMARS["bootstrap"], "-p", "bench_lang", chdir: dir
  run(*CC, "-I.", '-DHEADER="bench_lang.h"', "#{ROOT}/runners/bootstrap.c", "-o", "generated", chdir: dir)
  run(*CC, *("-mavx2" if RUBY_PLATFORM =~ /x86_64|amd64/), "#{ROOT}/runners/parse.c", *PARSE_SOURCES, "-o", "parse.c", chdir: dir)
  { "generated" => Parser.new("#{dir}/generated"), "src/parse.c" => Parser.new("#{dir}/parse.c") }
end

def measure(parser, input) = Result.new(*run(parser.path, input).split(",").map(&:to_f))

# --- Inputs of different shapes, for nest only ---

def number(rng) = rng.rand(1..99999).to_s

def nested_sum(rng, depth) = depth == 0 ? number(rng) : "(#{nested_sum(rng, depth - 1)} + #{number(rng)})"

def json_value(rng, depth)
  case rng.rand(depth > 0 ? 6 : 4)
  when 0 then rng.rand(-9999..9999)
  when 1 then "str_#{number(rng)}"
  when 2 then rng.rand(2) == 0
  when 3 then nil
  when 4 then Array.new(rng.rand(8)) { json_value(rng, depth - 1) }
  when 5 then Array.new(rng.rand(6)) { |i| ["f#{i}", json_value(rng, depth - 1)] }.to_h
  end
end

# Each makes a part, parts are joined up to the size.
SHAPES = [
  ["calc", "one long sum", "", " + ", "\n", ->(rng) { number(rng) }],
  ["calc", "100 nested ( )", "", "\n", "\n", ->(rng) { nested_sum(rng, 100) }],
  ["json", "array of numbers", "[", ",", "]", ->(rng) { number(rng) }],
  ["json", "100 nested objects", "[", ",", "]", ->(rng) { '{"a":' * 100 + number(rng) + "}" * 100 }],
  ["json", "mixed values", "[", ",", "]", ->(rng) { JSON.generate(json_value(rng, 6)) }]
]
SIZES = { "10 KB" => 10_000, "1 MB" => 1_000_000 }

def shape_input(shape, size)
  _, _, opening, separator, closing, part = shape
  rng = Random.new(42)
  parts = []
  total = 0
  while total < size
    parts << part.(rng)
    total += parts.last.size + separator.size
  end
  path = "#{BUILD}/input"
  File.write path, opening + parts.join(separator) + closing
  path
end

# --- Report ---

FileUtils.mkdir_p "#{ROOT}/results"
REPORT = File.open("#{ROOT}/results/report.md", "w")

def say(*lines) = [$stdout, REPORT].each { |out| out.puts lines }

def mb_per_s(input, result) = (File.size(input) / result.parse_us).round(1)

def table(headers, rows)
  say "| #{headers.join(' | ')} |", "|#{'---|' * headers.size}"
  rows.each { |row| say "| #{row.join(' | ')} |" }
  say ""
end

def compare(grammar, input)
  say "## #{File.basename(input)}, #{File.size(input) / 1000} KB", ""
  rows = BUILDERS.keys.map do |name|
    parser = build(name, grammar)
    result = measure(parser, input)
    [name, mb_per_s(input, result), result.memory_kb.to_i, name == "PackCC" ? "-" : result.edit_us.round, parser.generate_ms.round,
     parser.compile_ms.round, File.size(parser.path) / 1000]
  end
  table ["", "MB/s", "memory KB", "edit µs", "generate ms", "compile ms", "binary KB"], rows
end

def bootstrap
  say "## .nest files: the parser generated from bootstrap.nest, and src/parse.c", ""
  inputs = NEST_GRAMMARS.values_at("bootstrap", "kotlin")
  rows = build_nest_parsers.map do |name, parser|
    [name] + inputs.flat_map do |input|
      result = measure(parser, input)
      [mb_per_s(input, result), result.memory_kb.to_i, result.edit_us.zero? ? "-" : result.edit_us.round]
    end
  end
  table [""] + inputs.flat_map { |input| ["#{File.size(input) / 1000} KB: MB/s", "memory KB", "edit µs"] }, rows
end

def shapes
  say "## nest, by input", ""
  parsers = Hash.new { |cache, grammar| cache[grammar] = build("nest", grammar) }
  rows = SHAPES.map do |shape|
    grammar, name = shape
    [grammar, name] + SIZES.values.flat_map do |size|
      input = shape_input(shape, size)
      result = measure(parsers[grammar], input)
      [mb_per_s(input, result), result.edit_us.round]
    end
  end
  table ["", ""] + SIZES.keys.flat_map { |size| ["#{size}: MB/s", "edit µs"] }, rows
end

abort "#{NEST} not found, run: ruby config.rb release && ninja" unless File.executable?(NEST)
setup
INPUTS.each { |grammar, input| compare(grammar, input) }
shapes
bootstrap
