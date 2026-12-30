#!/usr/bin/env ruby

require 'optparse'
require 'set'

# scripts/mini-wasm-ld.rb -- links objects of `clang --target=wasm64` into one module: the part of LLVM's wasm-ld we need
# Usage: ruby scripts/mini-wasm-ld.rb --stack-size=N --export=NAME... -o output.wasm input1.o [input2.o ...]
#
# - Memory: the stack from address 0, so an overflow traps, then the data, then the heap from `__heap_base`.
# - It exports the memory and the given functions. What they don't reach is left out.
# - Functions with the attribute import_name become imports. Any other undefined symbol is an error.
# - Not supported, and an error: constructors, thread-locals, weak symbols, debug info.
#
# Object format: https://github.com/WebAssembly/tool-conventions/blob/main/Linking.md

PAGE_BYTESIZE = 65536
WEAK, LOCAL, UNDEFINED, EXPLICIT_NAME = 0x1, 0x2, 0x10, 0x40 # symbol flags

# Relocation type => what to write, and how: in N bytes of LEB128, or as an int64. Addresses have an addend.
# All values are positive and small, so signed and unsigned LEB128 are the same.
RELOCS = {
  0 => [:function, 5],
  6 => [:type, 5],
  7 => [:global, 5],
  14 => [:address, 10],
  15 => [:address, 10],
  16 => [:address, :int64],
  18 => [:table_slot, 10],
  19 => [:table_slot, :int64],
  20 => [:table, 5],
}

Function = Struct.new :type, :import, :at, :bytes, :relocs, keyword_init: true # `import` or `bytes`. `at`: offset in its section
Segment = Struct.new :at, :bytes, :relocs, :alignment, keyword_init: true
Sym = Struct.new :name, :kind, :flags, :item, :offset, keyword_init: true # item: Function or Segment, nil if undefined
Reloc = Struct.new :what, :format, :at, :target, :addend, keyword_init: true # target: Sym, or the bytes of a type

class Reader
  attr_reader :pos

  def initialize bytes
    @bytes = bytes
    @pos = 0
  end

  def eof?; @pos == @bytes.bytesize end

  def take size
    abort "unexpected end of a section" if @pos + size > @bytes.bytesize
    @pos += size
    @bytes.byteslice @pos - size, size
  end

  def byte; (take 1).ord end

  def uleb
    value = shift = 0
    loop do
      b = byte
      value |= (b & 0x7f) << shift
      shift += 7
      return value if b < 0x80
    end
  end

  def sleb
    start = @pos
    value = uleb
    bits = (@pos - start) * 7
    value[bits - 1] == 1 ? value - (1 << bits) : value
  end

  def bytes; take uleb end
  def vec; Array.new(uleb) { yield } end
end

class ObjectFile
  attr_reader :symbols, :has_table64

  def initialize path
    @path = path
    @types = []
    @functions = []
    @imports = Hash.new { |names, kind| names[kind] = [] } # kind of symbol => names
    @segments = []
    @symbols = []
    reader = Reader.new (File.binread path)
    fail "not a wasm object" if (reader.take 8) != "\0asm\1\0\0\0".b
    while not reader.eof?
      id = reader.byte
      read_section id, (Reader.new reader.bytes)
    end
  end

  private

  def fail message
    abort "#@path: #{message}"
  end

  def read_section id, r
    case id
    when 0 then read_custom r
    when 1 then @types = r.vec { read_type r }
    when 2 then r.vec { read_import r }
    when 3 then @defined = r.vec { Function.new type: @types[r.uleb], relocs: [] }
    when 10 then read_code r
    when 11 then @segments = r.vec { read_segment r }
    when 9, 12 # elements and data count: made anew, not needed
    else fail "section #{id} is not supported"
    end
  end

  def read_type r
    fail "only function types are supported" if r.byte != 0x60
    params, results = r.bytes, r.bytes # one byte per type
    "\x60".b << (uleb params.size) << params << (uleb results.size) << results
  end

  def read_import r
    import = [r.bytes, r.bytes]
    case r.byte
    when 0
      @imports[:function] << import[1]
      @functions << (Function.new type: @types[r.uleb], import: import, relocs: [])
    when 1
      @imports[:table] << import[1]
      r.byte
      @has_table64 = (read_limits r)[2] == 1
    when 2 then read_limits r
    when 3
      @imports[:global] << import[1]
      r.take 2
    else fail "import #{import.join '.'} is not supported"
    end
  end

  def read_limits r
    flags = r.byte
    r.uleb
    r.uleb if flags[0] == 1
    flags
  end

  def read_code r
    r.uleb
    @defined.each do |function|
      size = r.uleb
      function.at = r.pos
      function.bytes = r.take size
    end
    @functions.concat @defined
  end

  def read_segment r
    fail "only active data segments are supported" if r.uleb != 0
    r.byte # i64.const
    r.sleb
    r.byte # end
    size = r.uleb
    Segment.new at: r.pos, bytes: (r.take size), relocs: []
  end

  def read_custom r
    case r.bytes
    when "linking" then read_linking r
    when "reloc.CODE" then read_relocs r, @defined
    when "reloc.DATA" then read_relocs r, @segments
    when /^reloc\./ then fail "debug info is not supported"
    end
  end

  def read_linking r
    fail "unknown version of the linking section" if r.uleb != 2
    while not r.eof?
      id = r.byte
      part = Reader.new r.bytes
      case id
      when 5 then read_segment_info part
      when 8 then @symbols = part.vec { read_symbol part }
      else fail "part #{id} of the linking section is not supported" # 6: constructors, 7: comdat
      end
    end
  end

  def read_segment_info r
    infos = r.vec { [r.bytes, r.uleb, r.uleb] }
    @segments.zip infos do |segment, (name, alignment, flags)|
      fail "thread-local #{name} is not supported" if flags[1] == 1
      segment.alignment = 1 << alignment
    end
  end

  def read_symbol r
    kind = %i[function data global section tag table][r.byte]
    flags = r.uleb
    is_undefined = flags.anybits? UNDEFINED
    symbol = Sym.new kind: kind, flags: flags
    case kind
    when :data
      symbol.name = r.bytes
      if not is_undefined
        symbol.item = @segments[r.uleb]
        symbol.offset = r.uleb
        r.uleb
      end
    when :function, :global, :table
      index = r.uleb
      has_name = (not is_undefined or flags.anybits? EXPLICIT_NAME)
      symbol.name = has_name ? r.bytes : @imports[kind][index]
      symbol.item = @functions[index] if kind == :function and has_name
    else fail "a symbol for a #{kind} is not supported"
    end
    fail "weak symbol #{symbol.name} is not supported" if flags.anybits? WEAK
    symbol
  end

  def read_relocs r, items
    r.uleb # index of the section
    r.vec do
      type, at, index = r.byte, r.uleb, r.uleb
      what, format = RELOCS.fetch(type) { fail "relocation type #{type} is not supported" }
      addend = what == :address ? r.sleb : 0
      item = items.reverse_each.find { |i| i.at <= at }
      target = what == :type ? @types[index] : @symbols[index]
      item.relocs << (Reloc.new what: what, format: format, at: at - item.at, target: target, addend: addend)
    end
  end
end

class Linker
  def initialize objects, stack_size:, exports:
    @stack_size = stack_size
    @has_table64 = objects.any? &:has_table64
    @definitions = {}
    objects.flat_map(&:symbols).each { |symbol| define symbol }
    @exports = exports.map { |name|
      symbol = @definitions[name.b]
      abort "can't export #{name}, no such function" if symbol&.kind != :function
      [name, symbol.item]
    }.to_h
    collect
    place_data
  end

  def link
    code = vec(@functions.map { |f| sized (relocate f) }) # first, it adds types
    data = relocate_data
    signatures = @functions.map { |f| uleb (type_index f.type) }
    imports = @imports.map { |f| f.import.map { |name| sized name }.join << "\0" << (uleb (type_index f.type)) }
    exports = @exports.map { |name, f| (sized name) << "\0" << (uleb @function_index[f]) }
    table_size = uleb @table_slot.size + 1 # slot 0 is NULL
    slots = @table_slot.keys.map { |f| uleb @function_index[f] }

    [
      "\0asm\1\0\0\0".b,
      (section 1, (vec @types.keys)),
      (section 2, (vec imports)),
      (section 3, (vec signatures)),
      (section 4, (vec ["\x70#{@has_table64 ? "\5" : "\1"}".b << table_size << table_size])),
      (section 5, (vec ["\4".b << (uleb (align @heap_base, PAGE_BYTESIZE) / PAGE_BYTESIZE)])),
      (section 6, (vec ["\x7e\1\x42".b << (sleb @stack_size) << "\x0b"])), # __stack_pointer: mutable int64
      (section 7, (vec [(sized "memory") << "\2\0", *exports])),
      (section 9, (vec ["\0#{@has_table64 ? "\x42" : "\x41"}\1\x0b".b << (vec slots)])),
      (section 10, code),
      (section 11, (vec ["\0\x42".b << (sleb @data_start) << "\x0b" << (sized data)])),
    ].join
  end

  private

  # An import is a definition too: other objects may declare the function without the attribute.
  def define symbol
    return if symbol.item.nil? or symbol.flags.anybits? LOCAL
    old = @definitions[symbol.name]
    is_same_import = (old&.kind == :function and old.item.import and old.item.import == symbol.item.import)
    abort "duplicate symbol: #{symbol.name}" if old and not is_same_import
    @definitions[symbol.name] ||= symbol
  end

  def resolve symbol
    return symbol if symbol.flags.anybits? LOCAL
    @definitions[symbol.name] or abort "undefined symbol: #{symbol.name}"
  end

  # Finds all that the exports reach, and numbers it.
  def collect
    seen = Set.new.compare_by_identity
    items = @exports.values.select { |f| seen.add? f }
    @table_slot = {}.compare_by_identity
    items.each do |item| # it grows
      item.relocs.each do |reloc|
        case reloc.what
        when :global
          abort "undefined symbol: #{reloc.target.name}" if reloc.target.name != "__stack_pointer"
        when :function, :table_slot, :address
          next if heap_base? reloc
          target = (resolve reloc.target).item
          items << target if seen.add? target
          @table_slot[target] ||= @table_slot.size + 1 if reloc.what == :table_slot
        end
      end
    end

    functions, @segments = items.partition { |item| Function === item }
    @imports, @functions = functions.partition &:import
    @function_index = {}.compare_by_identity
    [*@imports, *@functions].each_with_index { |f, i| @function_index[f] = i }
    @types = {}
  end

  # Segments of zeros come last, and are not in the file.
  def place_data
    @filled, zeros = @segments.partition { |s| s.relocs.any? or s.bytes.match? (/[^\0]/n) }
    @data_start = @stack_size
    @address = {}.compare_by_identity
    @heap_base = [*@filled, *zeros].reduce @data_start do |address, segment|
      @address[segment] = align address, segment.alignment
      @address[segment] + segment.bytes.bytesize
    end
    @heap_base = align @heap_base, 16
  end

  def relocate_data
    @filled.reduce "".b do |data, segment|
      data.ljust(@address[segment] - @data_start, "\0") << (relocate segment)
    end
  end

  def relocate item
    item.relocs.each_with_object item.bytes.dup do |reloc, bytes|
      value = value_of reloc
      abort "relocation out of range" if value < 0
      encoded = reloc.format == :int64 ? [value].pack("q<") : (padded_leb value, reloc.format)
      bytes[reloc.at, encoded.bytesize] = encoded
    end
  end

  def value_of reloc
    case reloc.what
    when :type then type_index reloc.target
    when :global, :table then 0 # there is one of each
    when :function then @function_index.fetch (resolve reloc.target).item
    when :table_slot then @table_slot.fetch (resolve reloc.target).item
    when :address
      return @heap_base + reloc.addend if heap_base? reloc
      symbol = resolve reloc.target
      @address.fetch(symbol.item) + symbol.offset + reloc.addend
    end
  end

  def heap_base? reloc
    reloc.what == :address and reloc.target.name == "__heap_base"
  end

  def type_index type
    @types[type] ||= @types.size
  end

  def align address, alignment
    (address + alignment - 1) / alignment * alignment
  end

  def section id, bytes
    [id].pack("C") << (sized bytes)
  end
end

# --- Encoding ---

def uleb value
  bytes = "".b
  while value > 0x7f
    bytes << (value & 0x7f | 0x80)
    value >>= 7
  end
  bytes << value
end

def sleb value # not negative
  padded_leb value, value.bit_length / 7 + 1
end

def padded_leb value, size
  Array.new(size) { |i| (value >> (7 * i)) & 0x7f | (i < size - 1 ? 0x80 : 0) }.pack "C*"
end

def sized bytes
  (uleb bytes.bytesize) << bytes.b
end

def vec items
  (uleb items.size) << items.join.b
end

# --- Command line ---

exports = []
stack_size = output = nil
OptionParser.new do |o|
  o.on("--stack-size=N", Integer) { |n| stack_size = n }
  o.on("--export=NAME") { |name| exports << name }
  o.on("-o FILE") { |file| output = file }
end.parse!
abort "usage: mini-wasm-ld.rb --stack-size=N --export=NAME... -o output.wasm input.o..." if not (stack_size and output and ARGV.any?)
abort "the stack size must be a multiple of 16" if stack_size % 16 != 0

objects = ARGV.map { |path| ObjectFile.new path }
File.binwrite output, (Linker.new objects, stack_size: stack_size, exports: exports).link
