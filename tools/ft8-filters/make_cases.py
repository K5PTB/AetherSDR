#!/usr/bin/env python3
"""The test matrix for the decode-filter comparison.

One abstract case (the switch values, in OUR key names) is turned into both
sides' settings here: the WSJT-X names for the independent port
(wsjtx_filters_port.py) and our Ft8ToolConfig::Filters keys for
ft8_filters_driver.  Both sides get the same decode lines, built the way
Ft8ReceiveModel::deliverInjection builds jt9's line, and the same cty.dat, ADIF
log and tx log.

Inputs: the 463 off-air messages (e2e-results/parity/ours-diskdat.tsv) plus
synthetic lines for each switch.
"""
import datetime
import os
import re

HOME = os.path.expanduser('~')
TSV = HOME + '/ft8-jt9-probe/e2e-results/parity/ours-diskdat.tsv'
CTY = HOME + '/wsjtx/cty.dat'
ALLCALL7 = HOME + '/wsjtx/build-jt9/ALLCALL7.TXT'
JT9 = HOME + '/wsjtx/build-jt9/jt9'
MY_CALL = 'K1ABC'
MY_GRID = 'FN42'
BAND = '20m'
RX_OFFSET = 1500
TIME = 120000


def jt9_line(snr, dt, hz, msg):
    """Ft8ReceiveModel::deliverInjection's line (the message simplified, upper case)."""
    # jt9 pads the message with spaces to the end of its 64-column line (the parity run's jt9-file.txt)
    return '%06d%4d%5.1f%5d ~  %-40s' % (TIME, snr, dt, hz, ' '.join(msg.split()).upper())


def offair_lines():
    seen, out = set(), []
    with open(TSV) as f:
        next(f)
        for l in f:
            utc, snr, dt, hz, msg = l.rstrip('\n').split('\t')
            key = (int(hz), ' '.join(msg.split()).upper())
            if key in seen:
                continue
            seen.add(key)
            out.append(jt9_line(int(snr), float(dt), int(hz), msg))
    return out


# Synthetic lines: (snr, dt, hz, message).  The calls are K1ABC style fakes;
# the prefixes are chosen for the continents / entities they fall in.
SYNTH = [
    # one CQ from every continent, away from the Rx offset
    (-5, 0.1, 800, 'CQ DL1ABC JO31'), (-5, 0.1, 810, 'CQ JA1ABC PM95'), (-5, 0.1, 820, 'CQ VK2ABC QF56'),
    (-5, 0.1, 830, 'CQ ZS6ABC KG44'), (-5, 0.1, 840, 'CQ LU1ABC GF05'), (-5, 0.1, 850, 'CQ W1ABC FN42'),
    (-5, 0.1, 860, 'CQ KC4AAA RB32'), (-5, 0.1, 870, 'CQ KH6ABC BL01'), (-5, 0.1, 880, 'CQ TF3ABC HP94'),
    (-5, 0.1, 890, 'CQ 9A1ABC JN95'), (-5, 0.1, 900, 'CQ VP9ABC FM72'), (-5, 0.1, 910, 'CQ PJ4ABC FK52'),
    (-5, 0.1, 920, 'CQ G3ABC IO91'), (-5, 0.1, 930, 'CQ EA8ABC IL28'), (-5, 0.1, 940, 'CQ ZL1ABC RF73'),
    (-5, 0.1, 950, 'CQ FR1ABC LG79'), (-5, 0.1, 960, 'CQ SV9ABC KM25'), (-5, 0.1, 970, 'CQ OH0ABC KP20'),
    # directional, DX, QRZ, POTA-style
    (-5, 0.1, 1000, 'CQ DX K2ABC FN20'), (-5, 0.1, 1010, 'CQ NA DL2ABC JO40'), (-5, 0.1, 1020, 'CQ 123 K3ABC FM19'),
    (-5, 0.1, 1030, 'QRZ DL3ABC JO41'), (-5, 0.1, 1040, 'CQDX K4ABC EM73'),
    # calls to us and from us, at, near and away from the Rx offset
    (-8, 0.2, 1500, 'K1ABC DL1ABC -10'), (-8, 0.2, 1505, 'K1ABC W9XYZ R-12'), (-8, 0.2, 1520, 'K1ABC W9XYZ RR73'),
    (-8, 0.2, 1600, 'K1ABC JA2ABC 73'), (-8, 0.2, 1700, 'DL1ABC K1ABC -05'), (-8, 0.2, 1710, 'DL1ABC K1ABC R-06'),
    (-8, 0.2, 1490, 'W9XYZ DL4ABC JO30'), (-8, 0.2, 1511, 'W9XYZ DL5ABC JO30'), (-8, 0.2, 1489, 'W9XYZ DL6ABC JO30'),
    (-8, 0.2, 1500, '<K1ABC> W9XYZ -03'), (-8, 0.2, 1750, 'K1ABC/P W9XYZ -03'), (-8, 0.2, 1760, 'W9XYZ/P K1ABC -03'),
    (-8, 0.2, 1770, 'PJ4/K1ABC W9XYZ -03'), (-8, 0.2, 1780, 'K1ABC <PJ4/W1XX> R-03'),
    (-8, 0.2, 1790, 'DE K1ABC W9XYZ'), (-8, 0.2, 1795, 'W9XYZ DE K1ABC'),
    # 73s, RR73, free text, hashed, combined (Fox style)
    (-5, 0.1, 1100, 'W9XYZ DL1ABC 73'), (-5, 0.1, 1110, 'W9XYZ DL1ABC RR73'), (-5, 0.1, 1120, 'TNX 73 GL'),
    (-5, 0.1, 1130, '<...> W1AW/0 RR73'), (-5, 0.1, 1140, 'W9XYZ RR73; DL1ABC <K2ABC> -12'),
    (-5, 0.1, 1150, 'W9XYZ <DL1ABC> R-05'), (-5, 0.1, 1160, 'CQ POTA W3ABC FM19'),
    (-5, 0.1, 1170, 'N1ABC W2ABC 73'), (-5, 0.1, 1180, 'N1ABC W2ABC RRR'), (-5, 0.1, 1185, 'HELLO WORLD'),
    (-5, 0.1, 1190, 'W9XYZ'), (-5, 0.1, 1195, 'CQ W5ABC'),
    # words that hit the list entries below (anywhere vs. second word)
    (-5, 0.1, 1200, 'W3BGE K2JB EM85'), (-5, 0.1, 1210, 'K2JB W3BGE -10'), (-5, 0.1, 1220, 'N4FJB W3ABC R-04'),
    (-5, 0.1, 1230, 'CQ W3ZZZ FM19'), (-5, 0.1, 1240, 'AA1AAA W3ZZZ FM19'), (-5, 0.1, 1250, 'DL1ZZZ W3AAA -01'),
    (-5, 0.1, 1260, 'KB9ZZZ DL2ZZZ -01'), (-5, 0.1, 1270, 'CQ NA W3QQQ FM19'), (-5, 0.1, 1280, 'W3QQQ K1QQQ FN42'),
    # snr and dt corners for the false-decode rules
    (-22, 0.2, 1300, 'W9XYZ DL1ABC R-22'), (-25, 0.2, 1310, 'CQ DL9ABC JO31'), (-19, 0.2, 1320, 'W9XYZ DL1ABC R-19'),
    (-16, 0.2, 1330, 'W9XYZ DL1ABC R-16'), (-13, 0.2, 1340, 'W9XYZ/P DL1ABC/P -13'), (-14, 2.1, 1350, 'W9XYZ DL1ABC -14'),
    (-16, 2.1, 1360, 'W9XYZ DL1ABC -16'), (-21, -1.2, 1370, 'W9XYZ DL1ABC -21'), (-21, 2.3, 1380, 'W9XYZ DL1ABC -21'),
    (-19, 0.3, 1390, '<...> W9XYZ R-19'), (-19, 0.3, 1395, '<A> <B> -19'), (-16, 0.3, 1397, 'W9XYZ DL1ABC/R -16'),
    (-17, 0.3, 1398, 'W1ABC/R DL1ABC/R -17'), (-14, 0.3, 1399, 'W1ABC/P DL1ABC/P R-14'),
    (-22, 0.3, 1410, 'ZZ9ZZZ QQ9QQQ -22'), (-22, 0.3, 1420, 'CQ QQ9QQQ'), (-23, 0.3, 1430, 'TNX 73 QRZ'),
    (-21, 0.3, 1440, 'XQ9ABCDE W9XYZ -21'),
]

# Calls in the log: (call, band, mode, days ago)
LOG = [
    ('DL1ABC', '20M', 'FT8', 400), ('W9XYZ', '40M', 'FT8', 400), ('JA1ABC', '20M', 'SSB', 400),
    ('VK2ABC', '20M', 'FT8', 0), ('W1ABC', '40M', 'FT8', 0), ('ZS6ABC', '20M', 'FT8', 1),
    ('LU1ABC', '15M', 'FT8', 1), ('K2JB', '20M', 'FT8', 400), ('W3BGE', '20M', 'FT8', 0),
    ('N4FJB', '20M', 'RTTY', 400),
]
IGNORE = ['DL2ABC', 'W3ZZZ', 'K2JB', 'DL1ABC']

# every list entry is matched WSJT-X style; each is chosen to expose one matching rule
LISTS = {
    'black_anywhere': ['W3', 'POTA'],
    'black_time': ['12', 'W9X'],            # "12" is in the time/report columns of the WSJT-X line
    'black_word': ['W3Q', 'DL1'],
    'white': ['DL', 'W3'],
    'pass': ['W3', 'K2'],
}


def default_switches():
    return dict(hideListOn=False, hideList=[], showOnlyOn=False, showOnly=[], alwaysPassOn=False, alwaysPass=[],
                callingOnly=False, twoDays=False, territory=['', '', '', ''], hideWorkedBand=False,
                hideWorkedToday=False, hideIgnored=False, hideContinents=[], hideTerritory=[False] * 4,
                ignoreList=[], cqOnly=False, bypass=False, forWaitAndPounceOnly=False, ignoreWorkedBand=False,
                ignoreWorkedToday=False, ignoreIgnored=False)


def pad12(l):
    return (list(l) + [''] * 12)[:12]


def to_port(sw, extra, today, yesterday, tx_log, allcall):
    """Our key names -> the WSJT-X port's."""
    return dict(
        my_call=MY_CALL, rx_freq=RX_OFFSET, band=BAND, mode='FT8', pounce=False, auto=bool(extra.get('armed')),
        spec_op='NONE', bypass=sw['bypass'], cq_only=sw['cqOnly'], filters_for_word2=sw['callingOnly'],
        filters_wp_only=sw['forWaitAndPounceOnly'], always_pass=sw['alwaysPassOn'], **{'pass': pad12(sw['alwaysPass'])},
        blacklisted=sw['hideListOn'], blacklist=pad12(sw['hideList']), whitelisted=sw['showOnlyOn'],
        whitelist=pad12(sw['showOnly']), hide_territory=list(sw['hideTerritory']), territory=list(sw['territory']),
        hide_b4=sw['hideWorkedBand'], hide_continents=list(sw['hideContinents']), hide_ignored=sw['hideIgnored'],
        hide_today=sw['hideWorkedToday'], ignore_ignored=sw['ignoreIgnored'], ignore_today=sw['ignoreWorkedToday'],
        ignore_b4=sw['ignoreWorkedBand'], two_days=sw['twoDays'], highlight_73=extra.get('also73', True),
        highlight_by_mode=extra.get('byMode', False), reduce_false_decodes=extra.get('reduceFalseDecodes', False),
        ignore_list=''.join(c + ',\n' for c in sw['ignoreList']), tx_log=tx_log, today=today,
        yesterday=yesterday, allcall7=allcall if extra.get('reduceFalseDecodes') else '')


def matrix():
    """[(name, switches, extra)] : each switch alone, several together, each with Bypass, CQ only with/without."""
    base = default_switches()

    def sw(**kw):
        d = dict(base)
        d.update(kw)
        return d

    alone = [
        ('none', sw(), {}),
        ('cqOnly', sw(cqOnly=True), {}),
        ('cqOnly-no73', sw(cqOnly=True), {'also73': False}),
        ('fdr', sw(), {'reduceFalseDecodes': True}),
        ('blacklist-anywhere', sw(hideListOn=True, hideList=LISTS['black_anywhere']), {}),
        ('blacklist-time-cols', sw(hideListOn=True, hideList=LISTS['black_time']), {}),
        ('blacklist-word2', sw(hideListOn=True, hideList=LISTS['black_word'], callingOnly=True), {}),
        ('whitelist-anywhere', sw(showOnlyOn=True, showOnly=LISTS['white']), {}),
        ('whitelist-word2', sw(showOnlyOn=True, showOnly=LISTS['white'], callingOnly=True), {}),
        ('alwaysPass-only', sw(alwaysPassOn=True, alwaysPass=LISTS['pass']), {}),
        ('alwaysPass+black', sw(alwaysPassOn=True, alwaysPass=LISTS['pass'], hideListOn=True, hideList=LISTS['black_anywhere']), {}),
        ('alwaysPass+black-word2', sw(alwaysPassOn=True, alwaysPass=LISTS['pass'], hideListOn=True,
                                      hideList=LISTS['black_word'], callingOnly=True), {}),
        ('black+white', sw(hideListOn=True, hideList=LISTS['black_anywhere'], showOnlyOn=True, showOnly=LISTS['white']), {}),
        ('workedBand', sw(hideWorkedBand=True), {}),
        ('workedBand-byMode', sw(hideWorkedBand=True), {'byMode': True}),
        ('workedToday', sw(hideWorkedToday=True), {}),
        ('workedToday-twoDays', sw(hideWorkedToday=True, twoDays=True), {}),
        ('hideIgnored', sw(hideIgnored=True, ignoreList=IGNORE), {}),
        ('hideIgnored-emptyList', sw(hideIgnored=True), {}),
        ('ignoreIgnored', sw(ignoreIgnored=True, ignoreList=IGNORE), {}),
        ('ignoreToday', sw(ignoreWorkedToday=True), {}),
        ('ignoreToday-twoDays', sw(ignoreWorkedToday=True, twoDays=True), {}),
        ('ignoreWorkedBand-armed', sw(ignoreWorkedBand=True), {'armed': True}),
        ('ignoreWorkedBand-idle', sw(ignoreWorkedBand=True), {}),
        ('wpOnly+black', sw(forWaitAndPounceOnly=True, hideListOn=True, hideList=LISTS['black_anywhere']), {}),
        ('wpOnly+continent', sw(forWaitAndPounceOnly=True, hideContinents=['EU']), {}),
    ]
    for c in ['EU', 'NA', 'AS', 'SA', 'AF', 'OC', 'AN']:
        alone.append(('continent-' + c, sw(hideContinents=[c]), {}))
    terr = ['Germany', 'Is.', 'U.S.A.', 'Rep.']
    for i in range(4):
        t = ['', '', '', '']
        t[i] = terr[i]
        h = [False] * 4
        h[i] = True
        alone.append(('territory%d-%s' % (i + 1, terr[i]), sw(territory=t, hideTerritory=h), {}))
    alone.append(('territory-unchecked', sw(territory=list(terr), hideTerritory=[False] * 4), {}))
    alone.append(('territory-empty-checked', sw(territory=['', '', '', ''], hideTerritory=[True] * 4), {}))

    together = [
        ('many-1', sw(hideContinents=['EU', 'AS'], hideWorkedBand=True, hideIgnored=True, ignoreList=IGNORE,
                       hideListOn=True, hideList=LISTS['black_anywhere']), {}),
        ('many-2', sw(hideWorkedToday=True, twoDays=True, showOnlyOn=True, showOnly=LISTS['white'],
                       territory=['Germany', '', '', ''], hideTerritory=[True, False, False, False]), {}),
        ('many-3', sw(alwaysPassOn=True, alwaysPass=LISTS['pass'], hideContinents=['EU', 'NA', 'OC'],
                       hideIgnored=True, ignoreList=IGNORE, hideWorkedToday=True, callingOnly=True), {}),
        ('many-4', sw(cqOnly=True, hideContinents=['EU'], hideListOn=True, hideList=LISTS['black_word'],
                       ignoreIgnored=True, ignoreList=IGNORE, ignoreWorkedToday=True), {}),
        ('many-5-fdr', sw(hideContinents=['AS'], showOnlyOn=True, showOnly=LISTS['white']), {'reduceFalseDecodes': True}),
    ]
    cases = alone + together
    out = []
    for name, s, e in cases:
        out.append((name, s, e))
        if name == 'none' or s == base and not e:
            continue
        b = dict(s)
        b['bypass'] = True
        out.append((name + '+BP', b, e))
    # CQ only with and without Bypass, alone and with a filter
    out.append(('cqOnly+BP', sw(cqOnly=True, bypass=True), {}))
    out.append(('cqOnly+continent-EU', sw(cqOnly=True, hideContinents=['EU']), {}))
    out.append(('cqOnly+continent-EU+BP', sw(cqOnly=True, hideContinents=['EU'], bypass=True), {}))
    out.append(('BP-alone', sw(bypass=True), {}))
    # unique names
    seen = set()
    res = []
    for n, s, e in out:
        if n in seen:
            continue
        seen.add(n)
        res.append((n, s, e))
    return res


def build(today=None):
    """-> (driver_doc, port_cases, adif_text, ports) ; port_cases is [(name, port_cfg)]."""
    today = today or datetime.datetime.now(datetime.timezone.utc).date()
    yesterday = today - datetime.timedelta(days=1)
    lines = offair_lines() + [jt9_line(*s) for s in SYNTH]
    seen, uniq = set(), []
    for l in lines:
        k = (l[15:20], l[24:])
        if k in seen:
            continue
        seen.add(k)
        uniq.append(l)
    adif = 'ADIF Export\n<adif_ver:5>3.1.1\n<programid:6>TEST\n<eoh>\n'
    tx_log = ''
    for call, band, mode, ago in LOG:
        d = today - datetime.timedelta(days=ago)
        adif += ('<call:%d>%s <band:%d>%s <mode:%d>%s <qso_date:8>%s <time_on:6>110000 <gridsquare:4>AA00 <eor>\n'
                 % (len(call), call, len(band), band, len(mode), mode, d.strftime('%Y%m%d')))
        if ago <= 1:
            tx_log += '%s,11:00:00,%s,\n' % (d.isoformat(), call)
    allcall = open(ALLCALL7, errors='replace').read()
    ours_cases, port_cases = [], []
    for name, sw, extra in matrix():
        ours_cases.append({'name': name, 'lines': uniq,
                           'ours': {'filters': sw, 'also73': extra.get('also73', True), 'byMode': extra.get('byMode', False),
                                    'reduceFalseDecodes': extra.get('reduceFalseDecodes', False),
                                    'armed': extra.get('armed', False)}})
        port_cases.append((name, to_port(sw, extra, today.isoformat(), yesterday.isoformat(), tx_log, allcall)))
    doc = {'myCall': MY_CALL, 'myGrid': MY_GRID, 'ctyFile': CTY, 'adif': None, 'rxOffset': RX_OFFSET, 'band': BAND,
           'dialMhz': 14.074, 'jt9': JT9, 'cases': ours_cases}
    return doc, port_cases, adif, uniq
