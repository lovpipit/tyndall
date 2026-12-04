#!/usr/bin/env python3
"""Reads a built binary's disassembly: is anything in it written for AVX or later?

The plug-in is built for AVX2. What runs before the processor has been asked (the shell a host
loads, the application's entry point: src/shell, ARCHITECTURE 13.6) must not be, or a processor
without AVX2 stops there with an illegal instruction. There is no such machine to try it on, so
this reads what the compiler and the linker actually produced.

  check_baseline.py --dumpbin <dumpbin.exe> --map <linker map> <binary>
      Every instruction of the binary. One that needs AVX or later (VEX or EVEX encoded) fails the
      check unless it lies in the C/C++ runtime's own code (memcpy and the like, which ask the
      processor themselves before they take that path).

  ... --object <part of an object's name> [--entry <symbol>]
      Only the functions that came from that object (and: the binary's entry point is that symbol).
      For the application, which is AVX2 everywhere else.

  ... --expect-wide
      The other way round: passes only when such instructions are found outside the runtime. Run on
      the engine, to show that this reader finds them where they are.

The linker map says which object every function came from; dumpbin (next to link.exe) disassembles.
Exit code 0: as expected. 1: not. 2: could not be checked.

dumpbin reads the code section straight through, and the compiler keeps data in it: the tables of
its switch statements, after the function they belong to. Two consequences, both dealt with here:
  - a table's bytes read as instructions can look like anything, AVX included. Such a find is set
    aside only when it is provably a table: under one of the compiler's own labels ($LN...), and
    every four bytes from there to the next symbol are the address of a place inside the function
    just before it. (Counted and reported.)
  - after data, the reading can be out of step with the real instructions for a while and miss
    some. So every function whose first byte was not taken for the start of an instruction is read
    again from its own start, and what is found there replaces what the first reading said.
"""

import argparse
import bisect
import re
import struct
import subprocess
import sys

# Libraries whose code asks the processor before using what it may not have.
RUNTIME_LIBRARIES = ('libcmt', 'libvcruntime', 'libucrt', 'libcpmt', 'libconcrt', 'msvcrt', 'msvcprt', 'vcruntime', 'ucrt', 'oldnames')

# Mnemonics that begin with v and are not vector instructions.
NOT_WIDE = {'verr', 'verw', 'vmcall', 'vmclear', 'vmfunc', 'vmlaunch', 'vmload', 'vmmcall', 'vmptrld', 'vmptrst', 'vmread', 'vmresume',
            'vmrun', 'vmsave', 'vmwrite', 'vmxoff', 'vmxon'}
# BMI1 / BMI2: VEX encoded, illegal where the processor has no AVX.
WIDE_SCALAR = {'andn', 'bextr', 'blsi', 'blsmsk', 'blsr', 'bzhi', 'mulx', 'pdep', 'pext', 'rorx', 'sarx', 'shlx', 'shrx'}
# AVX-512's mask registers (VEX encoded too).
MASK = re.compile(r'k(mov|ortest|test|andn|and|xnor|xor|or|not|add|shiftl|shiftr|unpck)[bwdq]{1,2}$')
# Counted and reported, not failed: the standard library's own uses of these three (<bit>, inlined
# into whoever calls it) ask the processor first. (Unasked, LZCNT and TZCNT would run as BSR and
# BSF on an older processor: no fault, but another answer; POPCNT would fault before 2008.)
NOTED = {'lzcnt', 'tzcnt', 'popcnt'}

SYMBOL = re.compile(r'^ ([0-9a-f]{4}):([0-9a-f]{8})\s+(\S+)\s+([0-9a-f]{16})\s+(.*)$')
ENTRY = re.compile(r'^ entry point at\s+([0-9a-f]{4}):([0-9a-f]{8})')
STAMP = re.compile(r'^ Timestamp is ([0-9a-f]{8})')
INSTRUCTION = re.compile(r'^\s+([0-9A-Fa-f]{16}):\s+([a-z][a-z0-9]*)')


def is_wide(mnemonic):
    return (mnemonic.startswith('v') and mnemonic not in NOT_WIDE) or mnemonic in WIDE_SCALAR or MASK.match(mnemonic) is not None


def read_map(path):
    """The map's symbols as a list of (address, name, object, is a function, segment:offset), by address; the entry point's segment:offset; the link's timestamp."""
    symbols = []
    entry = None
    stamp = None
    with open(path, encoding='utf-8', errors='replace') as lines:
        for line in lines:
            line = line.rstrip('\r\n')
            found = SYMBOL.match(line)
            if found:
                segment, offset, name, address, rest = found.groups()
                if segment == '0000':
                    continue  # absolute values, not places
                # After the address: optional one-letter marks (f: a function, i: folded), then Lib:Object.
                parts = rest.split()
                marks = []
                while parts and len(parts[0]) == 1:
                    marks.append(parts.pop(0))
                where = rest[rest.index(parts[0]):] if parts else ''
                symbols.append((int(address, 16), name, where, 'f' in marks, segment + ':' + offset))
                continue
            found = ENTRY.match(line)
            if found:
                entry = found.group(1) + ':' + found.group(2)
                continue
            found = STAMP.match(line)
            if found and stamp is None:
                stamp = int(found.group(1), 16)
    symbols.sort(key=lambda s: s[0])
    return symbols, entry, stamp


def in_runtime(where):
    library = where.split(':', 1)[0].lower() if ':' in where else ''
    library = library.replace('\\', '/').rsplit('/', 1)[-1]
    return any(library.startswith(name) for name in RUNTIME_LIBRARIES)


class Image:
    """The binary's own bytes by address (PE32+), and which addresses are code."""

    def __init__(self, path):
        with open(path, 'rb') as file:
            self.data = file.read()
        header = struct.unpack_from('<I', self.data, 0x3C)[0]
        if self.data[header:header + 4] != b'PE\0\0':
            raise RuntimeError('%s is not a PE file' % path)
        count = struct.unpack_from('<H', self.data, header + 6)[0]
        optional_size = struct.unpack_from('<H', self.data, header + 20)[0]
        optional = header + 24
        self.stamp = struct.unpack_from('<I', self.data, header + 8)[0]  # of the link: the map carries the same
        if struct.unpack_from('<H', self.data, optional)[0] != 0x20B:
            raise RuntimeError('%s is not a 64-bit image' % path)
        self.base = struct.unpack_from('<Q', self.data, optional + 24)[0]
        self.sections = []  # (first address, size in memory, offset in the file, size in the file, is code)
        for i in range(count):
            at = optional + optional_size + 40 * i
            size, rva, raw_size, raw = struct.unpack_from('<IIII', self.data, at + 8)
            flags = struct.unpack_from('<I', self.data, at + 36)[0]
            self.sections.append((self.base + rva, size, raw, raw_size, bool(flags & 0x20000000)))

    def is_code(self, address):
        return any(code and first <= address < first + size for first, size, _, _, code in self.sections)

    def read(self, address, length):
        for first, size, raw, raw_size, _ in self.sections:
            if first <= address and address + length <= first + min(size, raw_size):
                return self.data[raw + address - first:raw + address - first + length]
        return None


def disassemble(dumpbin, binary, first=None, last=None):
    """Yields (address, mnemonic) of every instruction, or of those in [first, last]."""
    command = [dumpbin, '/nologo', '/disasm:nobytes']
    if first is not None:
        command.append('/range:0x%X,0x%X' % (first, last))
    command.append(binary)
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    for raw in process.stdout:
        found = INSTRUCTION.match(raw.decode('ascii', errors='replace'))
        if found:
            yield int(found.group(1), 16), found.group(2)
    if process.wait() != 0:
        raise RuntimeError('dumpbin failed on %s (exit code %d)' % (binary, process.returncode))


def main():
    parser = argparse.ArgumentParser(description='Is anything in this binary written for AVX or later?')
    parser.add_argument('binary')
    parser.add_argument('--dumpbin', required=True)
    parser.add_argument('--map', required=True)
    parser.add_argument('--object')
    parser.add_argument('--entry')
    parser.add_argument('--expect-wide', action='store_true')
    arguments = parser.parse_args()

    try:
        symbols, entry, stamp = read_map(arguments.map)
    except OSError as error:
        print('could not read the map: %s' % error)
        return 2
    if len(symbols) < 10:
        print('the map %s lists no symbols' % arguments.map)
        return 2
    try:
        image = Image(arguments.binary)
    except (OSError, RuntimeError, struct.error) as error:
        print('could not read the binary: %s' % error)
        return 2
    # (A map left over from another link would put every find under the wrong name.)
    if stamp != image.stamp:
        print('the map %s is not from the link that made %s (timestamps %s and %08x)'
              % (arguments.map, arguments.binary, 'none' if stamp is None else '%08x' % stamp, image.stamp))
        return 2
    addresses = [s[0] for s in symbols]

    def owner(address):
        index = bisect.bisect_right(addresses, address) - 1
        return symbols[index] if index >= 0 else None

    def end_of(address):
        """Where what starts at this symbol's address ends: the next symbol's address."""
        after = bisect.bisect_right(addresses, address)
        return addresses[after] if after < len(addresses) else None

    def in_switch_table(image, address):
        """Is this address inside a switch statement's table of places (see the top of the file)?"""
        index = bisect.bisect_right(addresses, address) - 1
        if index < 0 or not symbols[index][1].startswith('$LN'):
            return False
        first, last = addresses[index], end_of(addresses[index])
        function = index
        while function >= 0 and not (symbols[function][3] and addresses[function] < first):
            function -= 1
        if last is None or function < 0:
            return False
        table = image.read(first, last - first)
        if table is None:
            return False
        table = table.rstrip(b'\xCC')  # (the filling up to the next function)
        if len(table) < 8 or len(table) % 4 != 0:
            return False
        places = struct.unpack('<%dI' % (len(table) // 4), table)
        return all(addresses[function] <= image.base + place < first for place in places)

    instructions = 0
    wide = []    # (address, mnemonic, symbol)
    noted = {}   # mnemonic -> count, outside the runtime
    inside_runtime = 0
    in_tables = 0
    read_again = 0
    try:
        if arguments.object:
            # Only that object's functions: each from its own address to the next symbol's.
            own = [i for i, s in enumerate(symbols) if s[3] and arguments.object in s[2]]
            if not own:
                print('no function from an object named *%s* in %s' % (arguments.object, arguments.map))
                return 2
            if arguments.entry:
                at_entry = [symbols[i] for i in own if symbols[i][1] == arguments.entry]
                if not at_entry:
                    print('FAILED: %s is not among the functions of *%s*' % (arguments.entry, arguments.object))
                    return 1
                if entry != at_entry[0][4]:
                    print('FAILED: the entry point is at %s, %s is at %s' % (entry, arguments.entry, at_entry[0][4]))
                    return 1
                print('the entry point is %s' % arguments.entry)
            for i in own:
                first = symbols[i][0]
                following = [a for a in addresses[i + 1:i + 50] if a > first]
                if not following:
                    print('no symbol after %s to end it at' % symbols[i][1])
                    return 2
                count = 0
                for address, mnemonic in disassemble(arguments.dumpbin, arguments.binary, first, following[0] - 1):
                    count += 1
                    if is_wide(mnemonic):
                        wide.append((address, mnemonic, symbols[i]))
                    elif mnemonic in NOTED:
                        noted[mnemonic] = noted.get(mnemonic, 0) + 1
                print('  %-40s %5d instructions  (%s)' % (symbols[i][1][:40], count, symbols[i][2]))
                if count == 0:
                    print('nothing was disassembled for %s' % symbols[i][1])
                    return 2
                instructions += count
        else:
            starts = set()
            found = {}  # address -> mnemonic, the wide and the noted ones
            for address, mnemonic in disassemble(arguments.dumpbin, arguments.binary):
                starts.add(address)
                if is_wide(mnemonic) or mnemonic in NOTED:
                    found[address] = mnemonic
            instructions = len(starts)
            if instructions < 1000:
                print('only %d instructions were disassembled from %s' % (instructions, arguments.binary))
                return 2
            # Functions the straight reading was out of step at: read again from their own start.
            again = []  # (first, end), by address
            for symbol in symbols:
                if symbol[3] and symbol[0] not in starts and image.is_code(symbol[0]) and not in_runtime(symbol[2]):
                    last = end_of(symbol[0])
                    if last is not None and (not again or again[-1][0] != symbol[0]):
                        again.append((symbol[0], last))
            if len(again) > 400:
                print('%d functions do not start where an instruction starts: is %s the map of this binary?' % (len(again), arguments.map))
                return 2
            if again:
                firsts = [a[0] for a in again]

                def is_read_again(address):
                    index = bisect.bisect_right(firsts, address) - 1
                    return index >= 0 and address < again[index][1]

                found = {address: mnemonic for address, mnemonic in found.items() if not is_read_again(address)}
                for first, last in again:
                    for address, mnemonic in disassemble(arguments.dumpbin, arguments.binary, first, last - 1):
                        if is_wide(mnemonic) or mnemonic in NOTED:
                            found[address] = mnemonic
                read_again = len(again)
            for address, mnemonic in sorted(found.items()):
                symbol = owner(address)
                if symbol is not None and in_runtime(symbol[2]):
                    inside_runtime += 1
                elif not is_wide(mnemonic):
                    noted[mnemonic] = noted.get(mnemonic, 0) + 1
                elif in_switch_table(image, address):
                    in_tables += 1
                else:
                    wide.append((address, mnemonic, symbol))
    except (OSError, RuntimeError) as error:
        print('could not disassemble: %s' % error)
        return 2

    print('%d instructions read; %d for AVX or later outside the runtime library, %d (with LZCNT/TZCNT/POPCNT) inside it'
          % (instructions, len(wide), inside_runtime))
    if in_tables or read_again:
        print("%d set aside as data (bytes of a switch statement's table); %d functions read again from their own start"
              % (in_tables, read_again))
    if noted:
        print('noted, not failed (LZCNT and TZCNT run as BSR and BSF on older processors; the standard library asks before POPCNT): '
              + ', '.join('%s x %d' % item for item in sorted(noted.items())))
    by_place = {}
    for address, mnemonic, symbol in wide:
        place = (symbol[2] if symbol else '?', symbol[1] if symbol else '?')
        by_place.setdefault(place, []).append((address, mnemonic))
    shown = sorted(by_place.items(), key=lambda item: -len(item[1]))
    for (where, name), found in shown[:12]:
        print('  %5d in %s  %s  (first: %s at %X)' % (len(found), where, name[:60], found[0][1], found[0][0]))
    if len(shown) > 12:
        print('  ... and %d more functions' % (len(shown) - 12))

    if arguments.expect_wide:
        if wide:
            print('as expected: this binary is built for AVX or later, and the check sees it')
            return 0
        print('FAILED: no AVX instruction found in a binary that is built for it; the check cannot be relied on')
        return 1
    if wide:
        print('FAILED: code that runs before the processor has been asked uses AVX or later')
        return 1
    print('passed: nothing here needs AVX or later')
    return 0


if __name__ == '__main__':
    sys.exit(main())
