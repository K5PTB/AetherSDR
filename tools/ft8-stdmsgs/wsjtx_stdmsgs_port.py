#!/usr/bin/env python3
# FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
# 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
# WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
"""Independent Python port of WSJT-X's MainWindow::genStdMsgs and genCQMsg.

Written from the WSJT-X sources in ~/wsjtx ONLY.  Ported:
  widgets/mainwindow.cpp  genStdMsgs()   :9564-9806
                          genCQMsg()     :9466-9539
                          stdCall()      :9541-9553
                          shortList()    :12943-12952, m_pfx :478-529, m_sfx :530
                          msgtype()      :9992-10043 (only its text effect:
                                          t.toUpper(); the colours are cosmetic)
                          on_txrb4_doubleClicked() :8712-8719 (Send RR73 toggle)
  Radio.cpp               base_callsign() :155

Only the 77-bit modes (FT8, FT4) are ported: genStdMsgs returns at :9780
(`if (is77BitMode ()) return;`) before the type-1/type-2 compound-call code,
so for FT8/FT4 that code (and the Fox/Hound line at :9804) is unreachable.
"""
import json
import re
import sys

PFX = set("""1A 1S 3A 3B6 3B8 3B9 3C 3C0 3D2 3D2C 3D2R 3DA 3V 3W 3X 3Y 3YB 3YP
4J 4L 4S 4U1I 4U1U 4W 4X 5A 5B 5H 5N 5R 5T 5U 5V 5W 5X 5Z 6W 6Y 7O 7P 7Q 7X
8P 8Q 8R 9A 9G 9H 9J 9K 9L 9M2 9M6 9N 9Q 9U 9V 9X 9Y A2 A3 A4 A5 A6 A7 A9 AP
BS7 BV BV9 BY C2 C3 C5 C6 C9 CE CE0X CE0Y CE0Z CE9 CM CN CP CT CT3 CU CX CY0
CY9 D2 D4 D6 DL DU E3 E4 E5 EA EA6 EA8 EA9 EI EK EL EP ER ES ET EU EX EY EZ F
FG FH FJ FK FKC FM FO FOA FOC FOM FP FR FRG FRJ FRT FT5W FT5X FT5Z FW FY M MD
MI MJ MM MU MW H4 H40 HA HB HB0 HC HC8 HH HI HK HK0 HK0M HL HM HP HR HS HV HZ
I IS IS0 J2 J3 J5 J6 J7 J8 JA JDM JDO JT JW JX JY K KC4 KG4 KH0 KH1 KH2 KH3
KH4 KH5 KH5K KH6 KH7 KH8 KH9 KL KP1 KP2 KP4 KP5 LA LU LX LY LZ OA OD OE OH
OH0 OJ0 OK OM ON OX OY OZ P2 P4 PA PJ2 PJ7 PY PY0F PT0S PY0T PZ R1F R1M S0 S2
S5 S7 S9 SM SP ST SU SV SVA SV5 SV9 T2 T30 T31 T32 T33 T5 T7 T8 T9 TA TF TG
TI TI9 TJ TK TL TN TR TT TU TY TZ UA UA2 UA9 UK UN UR V2 V3 V4 V5 V6 V7 V8 VE
VK VK0H VK0M VK9C VK9L VK9M VK9N VK9W VK9X VP2E VP2M VP2V VP5 VP6 VP6D VP8
VP8G VP8H VP8O VP8S VP9 VQ9 VR VU VU4 VU7 XE XF4 XT XU XW XX9 XZ YA YB YI YJ
YK YL YN YO YS YU YV YV0 Z2 Z3 ZA ZB ZC4 ZD7 ZD8 ZD9 ZF ZK1N ZK1S ZK2 ZK3 ZL
ZL7 ZL8 ZL9 ZP ZS ZS8""".split())
SFX = {"P", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "A"}

STD_CALL_RE = re.compile(r'''
        ^\s*                                      # optional leading spaces
        ( [A-Z]{0,2} | [A-Z][0-9] | [0-9][A-Z] )  # part 1
        ( [0-9][A-Z]{0,3} )                       # part 2
        (/R | /P)?                                # optional suffix
        \s*$                                      # optional trailing spaces
''', re.X | re.I | re.A)


def std_call(w):  # mainwindow.cpp:9541
    return STD_CALL_RE.search(w) is not None


def base_callsign(callsign):  # Radio.cpp:155
    slash = callsign.find('/')
    if slash >= 0:
        right_size = len(callsign) - slash - 1
        if right_size >= slash:
            callsign = callsign[slash + 1:]
        else:
            callsign = callsign[:slash]
    return callsign.upper()


def short_list(callsign):  # :12943
    i1 = callsign.find('/')
    t1 = callsign[:i1]
    t2 = callsign[i1 + 1:]
    return t1 in PFX or t2 in SFX


def is_77bit(mode):  # :9556
    return mode in ('FT8', 'FT4', 'MSK144', 'FST4', 'Q65')


def asprintf_rpt(n):  # "%+2.2d"
    return '%+03d' % n if abs(n) < 100 else '%+d' % n


def qtoint(s):
    t = s.strip()
    return int(t) if re.fullmatch(r'[+-]?\d+', t) else 0


class State:
    """The member variables genStdMsgs reads and writes."""

    def __init__(self, **kw):
        self.my_call = 'K1ABC'
        self.my_grid = 'FN42'
        self.mode = 'FT8'
        self.spec_op = 'NONE'
        self.send_rr73 = False
        self.his_call = ''
        self.serial = 1                 # ui->sbSerialNumber
        self.fd_exchange = ''           # Configuration::Field_Day_Exchange
        self.rtty_exchange = ''         # Configuration::RTTY_Exchange
        self.cq_type = 'CQ'             # m_CQtype
        self.cb_cq_tx = False           # ui->cbCQTx enabled+visible+checked
        self.freq_nominal = 14074000
        self.individual_contest_name = False
        self.contest_name = ''
        self.keep_tx5 = False
        self.last_callsign = ''         # m_lastCallsign
        self.rpt = '-15'                # m_rpt
        for k, v in kw.items():
            setattr(self, k, v)


def gen_cq_msg(s):  # :9466
    tx6 = ''
    base = base_callsign(s.my_call)
    is_compound = s.my_call != base
    is_type_two = (not is_77bit(s.mode)) and is_compound and std_call(base) and not short_list(s.my_call)
    if len(s.my_call) and len(s.my_grid):
        grid = s.my_grid
        if s.cb_cq_tx:
            khz = s.freq_nominal // 1000 - s.freq_nominal // 1000000 * 1000
            if std_call(s.my_call) or is_type_two:
                tx6 = 'CQ %03d %s %s' % (khz, s.my_call, grid[:4])
            else:
                tx6 = 'CQ %03d %s' % (khz, s.my_call)
        else:
            if std_call(s.my_call) or is_type_two:
                tx6 = '%s %s %s' % (s.cq_type, s.my_call, grid[:4])
            else:
                tx6 = '%s %s' % (s.cq_type, s.my_call)
        tx6 = tx6.upper()
        tlist = tx6.split(' ')
        if (s.mode in ('FT4', 'FT8', 'MSK144', 'Q65')  # (|| "Q65" == m_mode is always true in WSJT-X, :9505)
                and s.spec_op not in ('NONE', 'HOUND', 'Q65_PILEUP')
                and (tlist[1] == s.my_call or tlist[2] == s.my_call)
                and std_call(s.my_call)):
            cq_str = ''
            if s.individual_contest_name and s.spec_op != 'FOX':
                cq_str = s.contest_name
            else:
                cq_str = {'NA_VHF': 'TEST', 'EU_VHF': 'TEST', 'FIELD_DAY': 'FD',
                          'RTTY': 'RU', 'WW_DIGI': 'WW', 'ARRL_DIGI': 'TEST'}.get(s.spec_op, '')
            if tlist[1] == s.my_call:
                tx6 = 'CQ ' + cq_str + ' ' + tlist[1] + ' ' + tlist[2]
            else:
                tx6 = 'CQ ' + cq_str + ' ' + tlist[2] + ' ' + tlist[3]
    return tx6


def gen_std_msgs(s, rpt, unconditional=False):
    """Returns dict tx1..tx6 (strings; None where WSJT-X leaves the box
    untouched, which for a fresh State means '').  s.last_callsign is updated."""
    tx = {k: '' for k in ('tx1', 'tx2', 'tx3', 'tx4', 'tx5', 'tx6')}
    tx['tx6'] = gen_cq_msg(s)
    his = s.his_call
    if not len(his):
        return tx
    my = s.my_call
    base = base_callsign(my)
    is_compound = my != base
    my_grid = s.my_grid[:4]
    his_base = base_callsign(his)
    mode77 = is_77bit(s.mode)

    b_my = std_call(my)
    b_his = std_call(his)
    t0 = his_base + ' ' + base + ' '
    t0s = his + ' ' + my + ' '
    if mode77 and b_his and b_my:
        t0 = his + ' ' + my + ' '
    t0a = '<' + his + '> ' + my + ' '
    t0b = his + ' <' + my + '> '
    t = t0 + my_grid
    if not b_my:
        t = t0a
    tx['tx1'] = t.upper()

    n = qtoint(rpt)
    rpt = asprintf_rpt(n)
    if mode77:
        sent = rpt
        nn = (n + 36) // 6 if (n + 36) >= 0 else -((-(n + 36)) // 6)   # C int division truncates
        if nn < 2:
            nn = 2
        if nn > 9:
            nn = 9
        rst = '5%1d9 ' % nn
        rs = rst[0:2]
        t = t0
        if not b_my:
            t = t0b
            tx['tx1'] = t0a.upper()
        if not b_his:
            t = t0a
            tx['tx1'] = (t0a + my_grid).upper()
        if s.spec_op in ('NA_VHF', 'WW_DIGI', 'ARRL_DIGI', 'Q65_PILEUP'):
            sent = my_grid
        if s.spec_op == 'FIELD_DAY':
            sent = s.fd_exchange
        if s.spec_op == 'RTTY':
            sent = rst + s.rtty_exchange
            t1 = s.rtty_exchange
            if t1 == 'DX' or t1 == '#':
                t1 = '%04d' % s.serial       # "%4.4d"
                sent = rst + t1
        if s.spec_op == 'EU_VHF':
            t = '<' + t0s.split(' ')[0] + '> <' + t0s.split(' ')[1] + '> '
            a = '%04d ' % s.serial
            sent = rs + a + s.my_grid
        tx['tx2'] = (t + sent).upper()
        if sent == rpt:
            tx['tx3'] = (t + 'R' + sent).upper()
        else:
            tx['tx3'] = (t + 'R ' + sent).upper()
        # FT4 RTTY "TU; " needs m_bDoubleClicked and timing state (:9660):
        # not modelled, see report.

    # (:9670-9680 is the MSK144 short message block, not reachable for FT8/FT4)
    rr = 'RR73' if s.send_rr73 else 'RRR'
    t = t0 + rr
    if s.mode in ('FT8', 'FT4', 'FST4', 'Q65'):
        if not b_his and b_my:
            t = his + ' <' + my + '> ' + rr
        if b_his and not b_my:
            t = '<' + his + '> ' + my + ' ' + rr
    tx['tx4'] = t.upper()

    t = t0 + '73'
    if s.mode in ('FT8', 'FT4', 'FST4', 'Q65'):
        if not b_his and b_my:
            t = his + ' <' + my + '> 73'
        if b_his and not b_my:
            t = '<' + his + '> ' + my + ' 73'
    if unconditional or his_base != s.last_callsign or not len(s.last_callsign):
        if not s.keep_tx5:
            tx['tx5'] = t.upper()
        s.last_callsign = his_base
    return tx


def txrb4_double_clicked(s):  # :8712 "Send RR73" toggle
    is_compound = s.my_call != base_callsign(s.my_call)
    s.send_rr73 = not ((is_compound and not short_list(s.my_call)) or s.send_rr73)
    if s.mode == 'FT4':
        s.send_rr73 = True


def main(argv):
    """cases.json: list of {state:{...}, rpt:"-12", unconditional:bool,
    toggle_rr73:bool} -> TSV: idx, tx1..tx6 (tab separated, '|' delimits)"""
    cases = json.load(open(argv[1]))
    for i, c in enumerate(cases):
        s = State(**c['state'])
        if c.get('toggle_rr73'):
            txrb4_double_clicked(s)
        tx = gen_std_msgs(s, c['rpt'], c.get('unconditional', False))
        print('\t'.join([str(i)] + [tx[k] for k in ('tx1', 'tx2', 'tx3', 'tx4', 'tx5', 'tx6')]))


if __name__ == '__main__':
    main(sys.argv)
