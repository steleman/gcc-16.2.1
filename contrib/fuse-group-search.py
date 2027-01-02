#!/usr/bin/env python3
"""Try every way to group loop nests that follow one another into fused nests.

Which loop nests of a row should share a loop depends on the machine: on the
sizes of its caches against the sizes of the arrays.  The loop advisor lists
the groupings with what the cache sizes say of each; this script measures
them.  It builds the program once for each grouping, runs it, and prints the
groupings from the fastest to the slowest.

In the source, put a macro where the number of the group goes:

    #pragma loopopt fuse_group(FG1)
    for (...) ...                       /* nest 1 */
    #pragma loopopt fuse_group(FG2)
    for (...) ...                       /* nest 2 */
    #pragma loopopt fuse_group(FG3)
    for (...) ...                       /* nest 3 */

Macros with one name and the numbers 1, 2, 3, ... are one row of nests, in
that order.  Only nests that are next to each other can be fused, so a row
of n nests has 2^(n-1) groupings: {1} {2} {3}, {1 2} {3}, {1} {2 3} and
{1 2 3} for three.  Rows with different names (FA1 FA2, FB1 FB2 FB3) are
searched one after the other, each with the other rows as written, and
the best grouping of each is then built together.

    fuse-group-search.py [options] -- compiler and its arguments

    fuse-group-search.py -- clang -O3 -march=native kernel.c main.c -lm
    fuse-group-search.py --run '{exe} 20' --cpu 4 -- gcc -O3 prog.c

The compiler is run with -D for each macro and -o for the program, which
are added to the arguments given.  Both Clang and GCC take the pragma.

What the program writes to its standard output must be the same for every
grouping; a grouping for which it is not is marked and left out of the
ranking (--no-check turns that off, for programs that print times).
"""

import argparse
import hashlib
import itertools
import os
import re
import shlex
import subprocess
import sys
import tempfile
import time

MACRO = re.compile(r'#\s*pragma\s+loopopt\b[^\n]*\bfuse_group\s*\(\s*'
                   r'([A-Za-z_][A-Za-z_0-9]*?)(\d+)\s*\)')


def find_rows(paths):
    """The rows of macros in the sources: name -> sorted numbers."""
    rows = {}
    for path in paths:
        try:
            with open(path, errors='replace') as f:
                text = f.read()
        except OSError:
            continue
        for name, number in MACRO.findall(text):
            rows.setdefault(name, set()).add(int(number))
    return {name: sorted(numbers) for name, numbers in rows.items()}


def groupings(n):
    """Every way to cut 1..n into groups of neighbours, as written first."""
    result = []
    for cuts in itertools.product((True, False), repeat=n - 1):
        groups, current = [], [1]
        for i, cut in enumerate(cuts):
            if cut:
                groups.append(current)
                current = []
            current.append(i + 2)
        groups.append(current)
        result.append(groups)
    return result


def text_of(groups, numbers):
    return ' '.join('{' + ' '.join(str(numbers[i - 1]) for i in g) + '}'
                    for g in groups)


def defines(name, numbers, groups, first):
    """-D options that give each nest of the row the number of its group."""
    out = []
    for k, group in enumerate(groups):
        for i in group:
            out.append('-D%s%d=%d' % (name, numbers[i - 1], first + k))
    return out


class Builder:
    def __init__(self, args, compiler):
        self.args = args
        self.compiler = compiler
        self.dir = tempfile.mkdtemp(prefix='fuse-search-')
        self.count = 0
        self.reference = None
        self.warned = False

    def measure(self, defs):
        """Builds and runs once per repetition: (seconds, same output)."""
        self.count += 1
        exe = os.path.join(self.dir, 'prog%d' % self.count)
        build = self.compiler + defs + ['-o', exe]
        done = subprocess.run(build, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
        if done.returncode != 0:
            sys.stderr.write('the build failed: %s\n%s\n'
                             % (' '.join(shlex.quote(a) for a in build),
                                done.stdout[-2000:]))
            return None, False
        # A pragma that the compiler does not take would make every
        # grouping the same program: say so, once.
        if not self.warned:
            lines = [l for l in done.stdout.splitlines() if 'loopopt' in l]
            if lines:
                self.warned = True
                sys.stderr.write('the compiler says of the pragma:\n  '
                                 + '\n  '.join(lines[:4]) + '\n')
        run = shlex.split(self.args.run.replace('{exe}', shlex.quote(exe)))
        if self.args.cpu is not None:
            run = ['taskset', '-c', str(self.args.cpu)] + run
        best, digest = None, None
        for _ in range(self.args.reps):
            start = time.perf_counter()
            try:
                done = subprocess.run(run, stdout=subprocess.PIPE,
                                      stderr=subprocess.DEVNULL,
                                      timeout=self.args.timeout)
            except subprocess.TimeoutExpired:
                return None, False
            seconds = time.perf_counter() - start
            if done.returncode != 0:
                sys.stderr.write('the program failed with status %d\n'
                                 % done.returncode)
                return None, False
            if self.args.time_from_output:
                found = re.findall(rb'[-+]?\d+\.\d+(?:[eE][-+]?\d+)?',
                                   done.stdout)
                if not found:
                    sys.stderr.write('no time in what the program wrote\n')
                    return None, False
                seconds = float(found[-1])
            else:
                digest = hashlib.sha256(done.stdout).hexdigest()
            best = seconds if best is None else min(best, seconds)
        if not self.args.keep:
            os.unlink(exe)
        if self.args.no_check or self.args.time_from_output:
            return best, True
        if self.reference is None:
            self.reference = digest
        return best, digest == self.reference


def main():
    parser = argparse.ArgumentParser(
        description='Measure every grouping of loop nests that follow one '
                    'another into fused nests.',
        epilog='See the comment at the top of the script for what to put '
               'in the source.')
    parser.add_argument('--run', default='{exe}',
                        help="how to run the program; {exe} is its path "
                             "(default: '{exe}')")
    parser.add_argument('--reps', type=int, default=3,
                        help='runs of each build; the fastest counts '
                             '(default 3)')
    parser.add_argument('--cpu', type=int,
                        help='the processor to run on, with taskset')
    parser.add_argument('--timeout', type=float, default=600,
                        help='seconds after which a run is given up '
                             '(default 600)')
    parser.add_argument('--max-nests', type=int, default=8,
                        help='the longest row that is searched (default 8: '
                             '128 groupings)')
    parser.add_argument('--min-gain', type=float, default=2.0,
                        help='percent by which a grouping must be faster '
                             'than the nests as written to be chosen '
                             '(default 2)')
    parser.add_argument('--time-from-output', action='store_true',
                        help='the time is the last number with a decimal '
                             'point that the program writes, not the time '
                             'of the run (for programs that time a part of '
                             'themselves); the output is then not compared')
    parser.add_argument('--no-check', action='store_true',
                        help='do not compare what the program writes')
    parser.add_argument('--keep', action='store_true',
                        help='keep the programs that were built')
    parser.add_argument('compiler', nargs=argparse.REMAINDER,
                        help='after --: the compiler and its arguments')
    args = parser.parse_args()
    compiler = args.compiler
    if compiler and compiler[0] == '--':
        compiler = compiler[1:]
    if not compiler:
        parser.error('give the compiler and its arguments after --')

    rows = find_rows([a for a in compiler[1:] if os.path.isfile(a)])
    if not rows:
        sys.exit('no "#pragma loopopt fuse_group(NAME<number>)" in the '
                 'source files given')
    for name, numbers in sorted(rows.items()):
        if len(numbers) > args.max_nests:
            sys.exit('row %s has %d nests, more than --max-nests=%d'
                     % (name, len(numbers), args.max_nests))

    builder = Builder(args, compiler)
    names = sorted(rows)
    # Every nest a group of its own: the program as written.  The groups of
    # different rows get different numbers, and all of them small ones: GCC
    # takes the numbers 1 to 254.
    base, used = {}, 1
    for name in names:
        base[name] = used
        used += len(rows[name])
    if used > 255:
        sys.exit('%d nests in all; the groups are numbered 1 to 254'
                 % (used - 1))
    apart = {name: [[i] for i in range(1, len(rows[name]) + 1)]
             for name in names}

    def all_defines(choice):
        out = []
        for name in names:
            out += defines(name, rows[name], choice[name], base[name])
        return out

    best = dict(apart)
    as_written = None
    for name in names:
        numbers = rows[name]
        if len(numbers) < 2:
            continue
        print('Row %s: %d nests, %d groupings'
              % (name, len(numbers), 2 ** (len(numbers) - 1)))
        results = []
        for groups in groupings(len(numbers)):
            choice = dict(apart)
            choice[name] = groups
            seconds, same = builder.measure(all_defines(choice))
            results.append((groups, seconds, same))
            if groups == apart[name] and seconds is not None:
                as_written = seconds
        first = results[0][1]
        ranked = sorted((r for r in results if r[1] is not None and r[2]),
                        key=lambda r: r[1])
        for groups, seconds, same in ranked:
            note = ''
            if first:
                note = '  %+.0f%%' % (100.0 * (seconds - first) / first)
            if groups == apart[name]:
                note += '  (as written)'
            print('  %8.3f s  %s%s' % (seconds, text_of(groups, numbers),
                                       note))
        for groups, seconds, same in results:
            if seconds is None:
                print('     failed   %s' % text_of(groups, numbers))
            elif not same:
                print('  DIFFERENT OUTPUT, %.3f s  %s'
                      % (seconds, text_of(groups, numbers)))
        # A gain that is smaller than what two runs of one program differ
        # by is no reason to change the source.
        if ranked and first and ranked[0][1] < first * (1 - args.min_gain
                                                        / 100.0):
            best[name] = ranked[0][0]
        elif ranked:
            print('  no grouping is faster than as written by more than '
                  '%g%%' % args.min_gain)

    if len([n for n in names if len(rows[n]) > 1]) > 1:
        seconds, same = builder.measure(all_defines(best))
        if seconds is not None and same:
            print('The best grouping of every row together: %.3f s' % seconds
                  + ('' if as_written is None else
                     ' (as written %.3f s)' % as_written))
    print('The fastest, as options of the compiler:')
    print('  ' + ' '.join(all_defines(best)))
    if not args.keep:
        try:
            os.rmdir(builder.dir)
        except OSError:
            pass
    else:
        print('The programs are in ' + builder.dir)


if __name__ == '__main__':
    main()
