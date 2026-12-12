"""Candidate variances between WSJT-X 3.0.2's genStdMsgs and the Generate Std Msgs of our QSO panel.
Each cites the WSJT-X file:line; the predicates are over (case, field, port text, our text)."""

CTX = {}


class Variance:
    def __init__(self, id, title, ref, pred):
        self.id, self.title, self.ref, self.pred = id, title, ref, pred

    def applies(self, case, field, port, ours):
        return bool(self.pred(case, field, port, ours))


def v_truncated(case, field, port, ours):
    # WSJT-X's Tx boxes have no length limit (mainwindow.ui); ours stop at 37 characters.
    return len(port[field]) > 37 and port[field][:37] == ours[field]


def v_fox_cq(case, field, port, ours):
    # m_cqStr is only set for the activities with a CQ word: in Fox mode a cold start gives "CQ  CALL GRID" (two spaces).
    return case['specOp'] == 6 and field == 'tx6' and port[field].replace('CQ  ', 'CQ ') == ours[field]


def v_q65(case, field, port, ours):
    # Q65 Pileup is not one of our activities: the window sends the plain messages.
    if case['specOp'] != 9:
        return False
    import make_cases
    m = CTX['port']
    s = m.State(**dict(make_cases.to_state(case), spec_op='NONE'))
    return m.gen_std_msgs(s, str(case['rpt']))[field] == ours[field]


def v_rr73_guard(case, field, port, ours):
    # Double-clicking Tx4 refuses RR73 for a compound call that is not on the type-2 short list; the panel does not.
    return case['rr73'] == 2 and field == 'tx4' and port[field].endswith(' RRR') and ours[field] == port[field][:-3] + 'RR73'


ALL = [
    Variance('S1', 'Tx boxes stop at 37 characters (WSJT-X has no limit)', 'widgets/mainwindow.ui (tx1..tx4: no maxLength); mainwindow.cpp:9992-10043 msgtype()', v_truncated),
    Variance('S2', 'Fox mode: genCQMsg leaves m_cqStr empty, so WSJT-X on a cold start sends "CQ  CALL GRID"',
             'widgets/mainwindow.cpp:9505-9524, :473', v_fox_cq),
    Variance('S3', 'Q65 Pileup is not an activity of ours: the plain messages are made', 'widgets/mainwindow.cpp:9636', v_q65),
    Variance('S4', 'the Tx4 double-click RR73 toggle ignores the compound-call guard', 'widgets/mainwindow.cpp:8716-8717', v_rr73_guard),
]
