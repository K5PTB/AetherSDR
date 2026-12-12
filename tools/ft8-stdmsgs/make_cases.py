#!/usr/bin/env python3
"""The test matrix for the standard-message comparison: one list of abstract cases, turned into the port's State and into
the driver's JSON.  Special activity ids are WSJT-X's SpecialOperatingActivity (Configuration.hpp:318)."""
import itertools

OPS = {0: 'NONE', 1: 'NA_VHF', 2: 'EU_VHF', 3: 'FIELD_DAY', 4: 'RTTY', 5: 'WW_DIGI', 6: 'FOX', 7: 'HOUND',
       8: 'ARRL_DIGI', 9: 'Q65_PILEUP'}
MY_CALLS = ['K1ABC', 'K1ABC/P', 'PJ4/K1ABC', 'KH6/K1ABC/P', 'K1ABCDE']       # standard, /P suffix, prefix, both, nonstandard
HIS_CALLS = ['W9XYZ', 'W9XYZ/R', 'DL1ABC/P', 'PJ4/K1XX', 'VP2E/W9XYZ', '3DA0XYZ']
REPORTS = [-30, -12, -1, 0, 5, 9, 10, 20]
GRIDS = ['FN42', 'FN42AB', '']
SERIALS = [1, 9, 10, 99, 100, 999, 1000]


def cases():
    out = []

    def add(name, mode='FT8', my='K1ABC', grid='FN42', op=0, his='W9XYZ', rpt=-12, serial=1, fd='', rtty='', rr73=0,
            contest='', individual=False):
        out.append(dict(name=name, mode=mode, myCall=my, myGrid=grid, specOp=op, his=his, rpt=rpt, serial=serial,
                        fdExchange=fd, rttyExchange=rtty, rr73=rr73, contestName=contest, individual=individual))

    for mode in ('FT8', 'FT4'):
        for op in OPS:
            fd = '6A SNJ' if op == 3 else ''
            rtty = 'NJ' if op == 4 else ''
            for my, his in itertools.product(MY_CALLS, HIS_CALLS):
                for rpt in (-12, 5):
                    add('%s/op%d/%s/%s/%+d' % (mode, op, my, his, rpt), mode=mode, my=my, his=his, op=op, rpt=rpt, fd=fd, rtty=rtty)
    for mode in ('FT8', 'FT4'):
        for rpt in REPORTS:
            add('%s/rpt%+d' % (mode, rpt), mode=mode, rpt=rpt)
        for grid in GRIDS:
            for op in (0, 1, 2, 5, 8):
                add('%s/grid[%s]/op%d' % (mode, grid, op), mode=mode, grid=grid, op=op)
        for rr in (0, 1, 2):
            for my in MY_CALLS:
                for his in ('W9XYZ', 'PJ4/K1XX'):
                    add('%s/rr73-%d/%s/%s' % (mode, rr, my, his), mode=mode, my=my, his=his, rr73=rr)
    for s in SERIALS:
        for rpt in (-30, -12, 0, 9, 20):
            add('EUVHF/serial%d/%+d' % (s, rpt), op=2, serial=s, rpt=rpt)
            for ex in ('DX', '#', 'NJ', '0001', '1234', 'QC'):
                add('RTTY/%s/serial%d/%+d' % (ex, s, rpt), op=4, serial=s, rpt=rpt, rtty=ex)
    for fd in ('6A SNJ', '1D ENY', '32F WWA', '2B DX', '9A SDG'):
        for his in ('W9XYZ', 'PJ4/K1XX'):
            add('FD/%s/%s' % (fd, his), op=3, fd=fd, his=his)
    for rtty in ('NJ', 'DX', '#', '0001', 'AB', 'X99'):
        add('RTTY-ex/%s' % rtty, op=4, rtty=rtty)
    for name in ('TEST', 'ABCD', 'RU'):
        for op in (1, 3, 4, 5, 8):
            add('contestName/%s/op%d' % (name, op), op=op, contest=name, individual=True)
            add('contestName-off/%s/op%d' % (name, op), op=op, contest=name, individual=False)
    for my in MY_CALLS:
        for op in (0, 1, 3, 4, 5, 8):
            add('cq/%s/op%d' % (my, op), my=my, op=op, his='')
    seen, res = set(), []
    for c in out:
        if c['name'] in seen:
            continue
        seen.add(c['name'])
        res.append(c)
    return res


def to_state(c):
    return dict(my_call=c['myCall'], my_grid=c['myGrid'], mode=c['mode'], spec_op=OPS[c['specOp']],
                send_rr73=(c['rr73'] == 1 or c['mode'] == 'FT4'),   # FT4 sets m_send_RR73 on selection (mainwindow.cpp:10929)
                 his_call=c['his'], serial=c['serial'], fd_exchange=c['fdExchange'],
                rtty_exchange=c['rttyExchange'], individual_contest_name=c['individual'], contest_name=c['contestName'])
