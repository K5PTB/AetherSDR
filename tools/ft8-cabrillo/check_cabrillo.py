#!/usr/bin/env python3
"""Check a file against the Cabrillo 3.0 specification, from the published pages only:

  header tags  https://wwrof.org/cabrillo/cabrillo-v3-header/   (last updated 5 June 2025)
  QSO data     https://wwrof.org/cabrillo/cabrillo-qso-data/

  check_cabrillo.py FILE...              check files (exit 1 when any has an error)
  check_cabrillo.py --selftest           break a good file ~30 ways; each must be reported (exit 1 if one slips through)
  check_cabrillo.py --exchange-tokens N  words of the exchange a contest sends/receives (see EXCHANGE_WORDS)

Errors are what the pages require; warnings are what they only show in a template (column alignment: "All of the major
contest sponsors will also accept the fields in any column as long as there is a space between each item").
The exchange of each contest is defined by its sponsor, not by WWROF: EXCHANGE_WORDS records the word count of the contests
our tool supports (sponsor rules), so the received call can be found; it is the only knowledge not taken from the two pages.
"""
import datetime
import re
import sys

HEADER_URL = 'https://wwrof.org/cabrillo/cabrillo-v3-header/'
QSO_URL = 'https://wwrof.org/cabrillo/cabrillo-qso-data/'

# tag -> None (free text) | set of allowed values | callable(value) -> error text or None
BANDS = {'ALL', '160M', '80M', '40M', '20M', '15M', '10M', '6M', '4M', '2M', '222', '432', '902', '1.2G', '2.3G', '3.4G',
         '5.7G', '10G', '24G', '47G', '75G', '122G', '134G', '241G', 'LIGHT', 'VHF-3-BAND', 'VHF-FM-ONLY'}


def _regex(rx, what):
    return lambda v: None if re.fullmatch(rx, v) else 'not %s' % what


def _maxlen(n):
    return lambda v: None if len(v) <= n else 'longer than %d characters' % n


def _offtime(v):
    return None if re.fullmatch(r'\d{4}-\d{2}-\d{2} \d{4} \d{4}-\d{2}-\d{2} \d{4}', v) else 'not yyyy-mm-dd nnnn yyyy-mm-dd nnnn'


def _band(v):
    return None if v.upper() in BANDS else 'not a CATEGORY-BAND value'


TAGS = {
    'START-OF-LOG': None, 'END-OF-LOG': None,
    'CALLSIGN': _regex(r'[A-Z0-9/]+', 'a callsign (A-Z 0-9 /)'),
    'CONTEST': lambda v: None if re.fullmatch(r'[A-Z0-9-]{1,32}', v) else 'not 1-32 characters of A-Z, 0-9, hyphen',
    'CATEGORY-ASSISTED': {'ASSISTED', 'NON-ASSISTED'},
    'CATEGORY-BAND': _band,
    'CATEGORY-MODE': {'CW', 'DIGI', 'FM', 'RTTY', 'SSB', 'MIXED'},
    'CATEGORY-OPERATOR': {'SINGLE-OP', 'MULTI-OP', 'CHECKLOG'},
    'CATEGORY-POWER': {'HIGH', 'LOW', 'QRP'},
    'CATEGORY-STATION': {'DISTRIBUTED', 'FIXED', 'MOBILE', 'PORTABLE', 'ROVER', 'ROVER-LIMITED', 'ROVER-UNLIMITED',
                         'EXPEDITION', 'HQ', 'SCHOOL', 'EXPLORER'},
    'CATEGORY-TIME': {'6-HOURS', '8-HOURS', '12-HOURS', '24-HOURS'},
    'CATEGORY-TRANSMITTER': {'ONE', 'TWO', 'LIMITED', 'UNLIMITED', 'SWL'},
    'CATEGORY-OVERLAY': {'CLASSIC', 'ROOKIE', 'TB-WIRES', 'YOUTH', 'NOVICE-TECH', 'YL'},
    'CERTIFICATE': {'YES', 'NO'},
    'CLAIMED-SCORE': _regex(r'\d+', 'an integer (no commas, decimals or text)'),
    'CLUB': None, 'CREATED-BY': None,
    'EMAIL': lambda v: None if v == '' or re.fullmatch(r'[^@\s]+@[^@\s]+\.[^@\s]+', v) else 'not a valid email or blank',
    'GRID-LOCATOR': _regex(r'[A-Ra-r]{2}\d{2}([A-Xa-x]{2})?', 'a Maidenhead grid square'),
    'LOCATION': None,
    'NAME': _maxlen(75),
    'ADDRESS': _maxlen(45), 'ADDRESS-CITY': None, 'ADDRESS-STATE-PROVINCE': None, 'ADDRESS-POSTALCODE': None,
    'ADDRESS-COUNTRY': None,
    'OPERATORS': _maxlen(75),
    'OFFTIME': _offtime,
    'SOAPBOX': _maxlen(75),
    'QSO': None, 'DEBUG': None,
}
QSO_MODES = {'CW', 'PH', 'FM', 'RY', 'DG'}
FREQ_LABELS = {'1800', '3500', '7000', '14000', '21000', '28000', '50', '70', '144', '222', '432', '902', '1.2G', '2.3G',
               '3.4G', '5.7G', '10G', '24G', '47G', '75G', '122G', '134G', '241G', 'LIGHT'}
# QSO line template (qso-data page), 1-based columns: "QSO: ***** ** yyyy-mm-dd nnnn *************"
TEMPLATE_COLS = {'freq': 6, 'mo': 12, 'date': 15, 'time': 26, 'call': 31}
# the sponsors' exchange word counts for the contests of our tool (rst is part of the exchange here)
EXCHANGE_WORDS = {'ARRL-FIELD-DAY': 2, 'ARRL-RTTY': 2, 'WW-DIGI': 1, 'ARRL-DIGI': 1, 'ARRL-VHF-JUN': 1, 'ARRL-VHF-JAN': 1,
                  'ARRL-VHF-SEP': 1, 'IARU-REG1-VHF': 3}


def check(text, name='<file>', exchange_words=None):
    """-> (errors, warnings), each a list of 'line N: text'."""
    errs, warns = [], []
    lines = text.split('\n')
    if lines and lines[-1] == '':
        lines.pop()                        # the final line terminator
    if not lines:
        return ['file is empty'], warns
    if lines[0].split(':')[0] != 'START-OF-LOG':
        errs.append('line 1: START-OF-LOG must be the first line')
    if lines[-1].split(':')[0] != 'END-OF-LOG':
        errs.append('line %d: END-OF-LOG must be the last line' % len(lines))
    contest = None
    callsign = None
    last_when = None
    for n, raw in enumerate(lines, 1):
        if raw != raw.rstrip() and not raw.startswith('QSO:'):
            warns.append('line %d: trailing whitespace' % n)
        if raw.strip() == '':
            errs.append('line %d: blank line' % n)
            continue
        m = re.match(r'([A-Za-z0-9-]+):(.*)$', raw)
        if not m:
            errs.append('line %d: not "<TAG>: value"' % n)
            continue
        tag, rest = m.group(1), m.group(2)
        if tag.startswith('X-'):
            continue                       # comment lines, ignored by checking software
        if tag not in TAGS:
            errs.append('line %d: unknown tag %s' % (n, tag))
            continue
        if tag == 'END-OF-LOG':
            if rest.strip() != '':
                errs.append('line %d: END-OF-LOG takes no value' % n)
            if n != len(lines):
                errs.append('line %d: END-OF-LOG is not the last line' % n)
            continue
        if rest != '' and not rest.startswith(' '):
            if tag == 'START-OF-LOG' and n == 1:
                # WSJT-X writes "START-OF-LOG:3.0" (ExportCabrillo.cpp:86) and sponsors' robots take it; ours matches
                # WSJT-X by Paul's ruling (2026-12-11), so this one is a warning, not an error.
                warns.append('line %d: %s: no space after the colon (as WSJT-X writes it; the spec shows one) (%s)'
                             % (n, tag, HEADER_URL))
            else:
                errs.append('line %d: %s: must be followed by a space (%s)' % (n, tag, HEADER_URL))
        value = rest.strip()
        if tag == 'START-OF-LOG':
            if n != 1:
                errs.append('line %d: START-OF-LOG is not the first line' % n)
            if value != '3.0':
                errs.append('line %d: START-OF-LOG value must be 3.0, found %r' % (n, value))
            continue
        if tag == 'QSO':
            _qso(n, rest, contest, callsign, exchange_words, errs, warns)
            when = _when(rest)
            if when and last_when and when < last_when:
                errs.append('line %d: QSO lines must be in chronological order' % n)
            last_when = when or last_when
            continue
        rule = TAGS[tag]
        if tag == 'CONTEST':
            contest = value
        if tag == 'CALLSIGN':
            callsign = value
        if rule is None:
            continue
        bad = None
        if isinstance(rule, set):
            bad = None if value in rule else 'not one of %s' % ', '.join(sorted(rule))
        else:
            bad = rule(value)
        if bad:
            errs.append('line %d: %s %r: %s' % (n, tag, value, bad))
    if not any(l.startswith('QSO:') for l in lines):
        warns.append('no QSO lines')
    return errs, warns


def _when(rest):
    w = rest.split()
    if len(w) >= 4 and re.fullmatch(r'\d{4}-\d{2}-\d{2}', w[2]) and re.fullmatch(r'\d{4}', w[3]):
        return w[2] + ' ' + w[3]
    return None


def _qso(n, rest, contest, callsign, exchange_words, errs, warns):
    w = rest.split()
    if len(w) < 8:
        errs.append('line %d: QSO has %d fields, needs freq mo date time call [exchange] call [exchange]' % (n, len(w)))
        return
    freq, mo, date, time_ = w[0], w[1], w[2], w[3]
    if not (freq in {x for x in FREQ_LABELS} or freq.upper() == 'LIGHT' or re.fullmatch(r'\d+(\.\d+)?', freq)):
        errs.append('line %d: frequency %r is neither kHz nor a band label' % (n, freq))
    if mo not in QSO_MODES:
        errs.append('line %d: mode %r is not CW, PH, FM, RY or DG' % (n, mo))
    try:
        if not re.fullmatch(r'\d{4}-\d{2}-\d{2}', date):
            raise ValueError
        datetime.date.fromisoformat(date)
    except ValueError:
        errs.append('line %d: date %r is not a UTC yyyy-mm-dd date' % (n, date))
    if not (re.fullmatch(r'\d{4}', time_) and int(time_[:2]) < 24 and int(time_[2:]) < 60):
        errs.append('line %d: time %r is not UTC nnnn 0000-2359' % (n, time_))
    nx = exchange_words if exchange_words is not None else EXCHANGE_WORDS.get(contest)
    if nx is None:
        errs.append('line %d: no exchange definition for contest %r (give --exchange-tokens)' % (n, contest))
        return
    if len(w) != 4 + 1 + nx + 1 + nx:
        errs.append('line %d: %d fields, but %s has %d exchange words each way (%d expected)' % (
            n, len(w), contest, nx, 4 + 2 + 2 * nx))
        return
    my, his = w[4], w[4 + 1 + nx]
    for label, c in (('sent call', my), ('received call', his)):
        if not re.fullmatch(r'[A-Z0-9/]+', c):
            errs.append('line %d: %s %r has characters other than A-Z, 0-9 and /' % (n, label, c))
    if callsign and my != callsign:
        warns.append('line %d: sent call %s differs from CALLSIGN %s' % (n, my, callsign))
    for tok in w[5:4 + 1 + nx] + w[4 + 2 + nx:]:
        if not re.fullmatch(r'[A-Za-z0-9/#+-]+', tok):
            errs.append('line %d: exchange word %r has unexpected characters' % (n, tok))
    # template alignment (a warning: the page accepts any column)
    for key, col in TEMPLATE_COLS.items():
        pass
    cols = {'freq': 5, 'mo': 11, 'date': 14, 'time': 25, 'call': 30}   # 0-based starts
    start = {'freq': w[0], 'mo': w[1], 'date': w[2], 'time': w[3], 'call': w[4]}
    pos = 5
    for key in ('freq', 'mo', 'date', 'time', 'call'):
        idx = ('QSO:' + rest).find(start[key], pos if key == 'freq' else pos)
        want = cols[key]
        if key == 'freq':
            ok = idx + len(start[key]) == 10                    # right-aligned in columns 6-10
        else:
            ok = idx == want
        if not ok:
            warns.append('line %d: %s is not at the template column %d' % (n, key, TEMPLATE_COLS[key]))
        pos = idx + len(start[key])


# ---------------------------------------------------------------- selftest
GOOD = """START-OF-LOG: 3.0
CONTEST: ARRL-FIELD-DAY
CALLSIGN: K1ABC
CATEGORY-OPERATOR: SINGLE-OP
CLAIMED-SCORE: 123
NAME: Test Operator
QSO: 14075 DG 2026-06-13 1800 K1ABC        6A SNJ        W9XYZ0       1D EMA
QSO:  7075 DG 2026-06-13 1802 K1ABC        6A SNJ        W9XYZ2       1D EMA
END-OF-LOG:
"""


def selftest():
    errs, warns = check(GOOD)
    if errs:
        print('SELFTEST FAIL: the good file is rejected: %s' % errs)
        return 1
    breaks = {
        'no START-OF-LOG first': lambda t: 'CONTEST: X\n' + t,
        'START-OF-LOG 2.0': lambda t: t.replace('START-OF-LOG: 3.0', 'START-OF-LOG: 2.0'),
        'no space after the colon': lambda t: t.replace('CALLSIGN: K1ABC', 'CALLSIGN:K1ABC'),   # START-OF-LOG:3.0 is WSJT-X's form, a warning
        'END-OF-LOG missing': lambda t: t.replace('END-OF-LOG:\n', ''),
        'END-OF-LOG with a value': lambda t: t.replace('END-OF-LOG:', 'END-OF-LOG: 1'),
        'lines after END-OF-LOG': lambda t: t + 'NAME: x\n',
        'unknown tag': lambda t: t.replace('NAME:', 'NOTATAG:'),
        'bad CATEGORY-OPERATOR': lambda t: t.replace('SINGLE-OP', 'SOLO'),
        'bad CATEGORY-POWER': lambda t: t + '' if False else t.replace('CALLSIGN: K1ABC', 'CALLSIGN: K1ABC\nCATEGORY-POWER: MEDIUM'),
        'bad CATEGORY-BAND': lambda t: t.replace('CALLSIGN: K1ABC', 'CALLSIGN: K1ABC\nCATEGORY-BAND: 20'),
        'score with a comma': lambda t: t.replace('123', '1,234'),
        'score with decimals': lambda t: t.replace('123', '12.5'),
        'contest with a space': lambda t: t.replace('ARRL-FIELD-DAY', 'ARRL FIELD DAY'),
        'contest over 32 characters': lambda t: t.replace('ARRL-FIELD-DAY', 'A' * 33),
        'name over 75 characters': lambda t: t.replace('Test Operator', 'N' * 76),
        'address over 45 characters': lambda t: t.replace('NAME:', 'ADDRESS: ' + 'A' * 46 + '\nNAME:'),
        'bad email': lambda t: t.replace('NAME:', 'EMAIL: nobody\nNAME:'),
        'bad grid': lambda t: t.replace('NAME:', 'GRID-LOCATOR: ZZ99\nNAME:'),
        'bad certificate': lambda t: t.replace('NAME:', 'CERTIFICATE: MAYBE\nNAME:'),
        'bad offtime': lambda t: t.replace('NAME:', 'OFFTIME: 2026-06-13 0100\nNAME:'),
        'mode SSB': lambda t: t.replace(' DG ', ' SSB ', 1),
        'mode lower case': lambda t: t.replace(' DG ', ' dg ', 1),
        'date with slashes': lambda t: t.replace('2026-06-13', '2026/06/13', 1),
        'impossible date': lambda t: t.replace('2026-06-13', '2026-02-30', 1),
        'time 2400': lambda t: t.replace(' 1800 ', ' 2400 '),
        'time with a colon': lambda t: t.replace(' 1800 ', ' 18:00 '),
        'bad frequency': lambda t: t.replace('14075', '14.07x', 1),
        'out of order': lambda t: t.replace(' 1802 ', ' 1759 '),
        'call with a comma': lambda t: t.replace('W9XYZ0', 'W9,XYZ0'),
        'exchange word missing': lambda t: t.replace('6A SNJ        W9XYZ0', '6A            W9XYZ0'),
        'blank line': lambda t: t.replace('NAME:', '\nNAME:'),
        'tag in lower case': lambda t: t.replace('NAME:', 'name:'),
        'empty file': lambda t: '',
    }
    bad = 0
    for what, fn in breaks.items():
        e, _w = check(fn(GOOD))
        print('  %-30s %s' % (what, ('rejected: ' + e[0]) if e else 'NOT REPORTED'))
        bad += 0 if e else 1
    print('SELFTEST %s' % ('FAIL: %d broken files slipped through' % bad if bad else 'PASS: all %d broken files are reported' % len(breaks)))
    return 1 if bad else 0


def main(argv):
    if '--selftest' in argv:
        return selftest()
    nx = None
    if '--exchange-tokens' in argv:
        i = argv.index('--exchange-tokens')
        nx = int(argv[i + 1])
        del argv[i:i + 2]
    status = 0
    for path in argv[1:]:
        errs, warns = check(open(path, errors='replace').read(), path, nx)
        print('%s: %d errors, %d warnings' % (path, len(errs), len(warns)))
        for e in errs:
            print('  ERROR   ' + e)
        seen = set()
        for w in warns:
            key = re.sub(r'line \d+', 'line N', w)
            if key not in seen:
                seen.add(key)
                print('  warning ' + w)
        status |= 1 if errs else 0
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv))
