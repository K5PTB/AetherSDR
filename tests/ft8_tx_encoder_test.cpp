// FT8/FT4 tool: the transmit encoder wrapper (Ft8TxEncoder) and the FT4 tone generator
// (Ft4Encode). The parser runs on output captured from WSJT-X 3.0.2's ft8code (built in
// ~/wsjtx/build-jt9); FT4 tones are checked against a committed table generated once from
// ft4code (symbol for symbol), and against a live ft4code when one is built. A live run
// of the real tools follows when they exist.
#include "models/Ft4Encode.h"
#include "models/Ft8TxEncoder.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include <cstdio>
#include <vector>

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

// Captured output, trimmed to the table and the channel-symbol block.
const char* kFt8Cq = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. CQ K5PTB EM13                         CQ K5PTB EM13                            1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 00000000100573271260504733616 3140652 67474212126035277247402503134 3140652
)CAP";
const char* kFt8Rr73 = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. K1ABC K5PTB RR73                      K1ABC K5PTB RR73                         1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 03224752350573271261742633505 3140652 23435162240761330104121062111 3140652
)CAP";
// ft8code's output for the FT4 path: the 77 source bits, no ft4code.
const char* kFt4Cq = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. CQ K5PTB EM13                         CQ K5PTB EM13                            1.  Standard msg                

Source-encoded message, 77 bits:
00000000000000000000000000100000010011101001111100101110100010000011011101001

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 00000000100573271260504733616 3140652 67474212126035277247402503134 3140652
)CAP";
const char* kFt8Qrp = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. K1ABC/QRP K5PTB -12                   K1ABC K5PTB -12                       *  1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 03224752350573271261746143063 3140652 47164723210464261652362321065 3140652
)CAP";
const char* kFt8LongFree = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. NOTAMESSAGE LONGWORD XXXXXXXXXXXXX    NOTAMESSAGE L                         *  0.0 Free text                   

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 35042153602156167570373501145 3140652 16472713454733217673607623605 3140652
)CAP";
const char* kFt8Free = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. TNX BOB 73 GL                         TNX BOB 73 GL                            0.0 Free text                   

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 20744714706333640177350001770 3140652 64642730654607244050367013053 3140652
)CAP";
const char* kFt8Hashed = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. <PJ4/K1ABC> K5PTB R-12                <PJ4/K1ABC> K5PTB R-12                   1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 00461340600573271262746143543 3140652 14474104444014246730127503004 3140652
)CAP";

// Golden FT4 data generated once from WSJT-X 3.0.2: the message, the 77 source bits
// ft8code prints, and the 103 tones ft4code prints (its 105 channel symbols minus the
// two R ramp symbols). Messages are ones both tools pack identically.
struct Ft4Golden { const char* message; const char* bits; const char* tones; };
const Ft4Golden kFt4Golden[] = {
    {"TNX BOB 73 GL",
     "01100011111011011100111011100010101001001010111000000111111101010000000000000",
     "0132033132021012111301100310122331023300322303312130022100303023112310000230101202030121300332123203201"},
    {"K1ABC W9XYZ 6A WI",
     "00001001101111011110001101010000110000101001001110111000001010001001100011000",
     "0132100223021333231012030131200111023221031323200031003120320210102310233133030230030012002102223113201"},
    {"W9XYZ K1ABC R 17B EMA",
     "00001100001010010011101110000000100110111101111000110101100000010001011100000",
     "0132101312123203021003321110102021023110333103320321213012303322102310132000313011100330200120211113201"},
    {"123456789ABCDEF012",
     "00100100011010001010110011110001001101010111100110111101111000000010010101000",
     "0132132302130311101130112202201031023211313213210033010013230212312310300312212131332300112131001303201"},
    {"CQ K1ABC FN42",
     "00000000000000000000000000100000010011011110111100011010100010100001100110001",
     "0132103311233031311022211311130221023122331233121020312120023303212310121232302300012010023332113303201"},
    {"K1ABC W9XYZ EN37",
     "00001001101111011110001101010000011000010100100111011100000010000101011001001",
     "0132100223021333231021012002331111023121233013000013231311102311112310021010122332102302303210201103201"},
    {"W9XYZ K1ABC -11",
     "00001100001010010011101110000000010011011110111100011010100111111010101000001",
     "0132101312123203021022211311130221023033011003010303112130012320002310333312223210232023002123001123201"},
    {"K1ABC W9XYZ R-09",
     "00001001101111011110001101010000011000010100100111011100001111111010101010001",
     "0132100223021333231021012002331111023333011033013321210300113232032310222010212120321020021321123123201"},
    {"W9XYZ K1ABC RRR",
     "00001100001010010011101110000000010011011110111100011010100111111010010010001",
     "0132101312123203021022211311130221023033013333130033131330111333022310323222000310031222202100111013201"},
    {"K1ABC W9XYZ 73",
     "00001001101111011110001101010000011000010100100111011100000111111010010100001",
     "0132100223021333231021012002331111023033013203021101021121300221332310023333213011232020233232331013201"},
    {"K1ABC W9XYZ RR73",
     "00001001101111011110001101010000011000010100100111011100000111111001110101001",
     "0132100223021333231021012002331111023033030213122232120130123211112310233100330322223103203112310213201"},
    {"CQ FD K1ABC FN42",
     "00000000000000000100100100010000010011011110111100011010100010100001100110001",
     "0132103311232000331022211311130221023122331233121110133102201123032310000330223020213323032002032213201"},
    {"CQ TEST K1ABC/R FN42",
     "00000000011000010101111110010000010011011110111100011010110010100001100110001",
     "0132103302222113031022211311130231023122331233023110300223222013022310013331132103022002302102002003201"},
    {"K1ABC/R W9XYZ EN37",
     "00001001101111011110001101011000011000010100100111011100000010000101011001001",
     "0132100223021333232021012002331111023121233013123200010303102321232310303332230323013213312122300133201"},
    {"W9XYZ K1ABC/R R FN42",
     "00001100001010010011101110000000010011011110111100011010111010100001100110001",
     "0132101312123203021022211311130231023222331233110303222233230031302310031311010000330001131010303113201"},
    {"K1ABC/R W9XYZ RR73",
     "00001001101111011110001101011000011000010100100111011100000111111001110101001",
     "0132100223021333232021012002331111023033030213001021301122123221232310111222022333332012212220211223201"},
    {"CQ TEST K1ABC FN42",
     "00000000011000010101111110010000010011011110111100011010100010100001100110001",
     "0132103302222113031022211311130221023122331233030221300210122311012310223310131332323133210022021303201"},
    {"W9XYZ <PJ4/K1ABC> -11",
     "00001100001010010011101110000000000110101001010110000101000111111010101000001",
     "0132101312123203021033330122222011023033011003000020310103133023032310021313031102332332012022000023201"},
    {"<PJ4/K1ABC> W9XYZ R-09",
     "00000011010100101011000010100000011000010100100111011100001111111010101010001",
     "0132103100200231011021012002331111023333011033021030303032012030102310232130022222220212301311031113201"},
    {"CQ W9XYZ EN37",
     "00000000000000000000000000100000011000010100100111011100000010000101011001001",
     "0132103311233031311021012002331111023121233013013323111201312301012310023321120102120103013030033123201"},
    {"<YW18FIFA> W9XYZ -11",
     "00000010101101000010101011000000011000010100100111011100000111111010101000001",
     "0132103023333302121021012002331111023033011003000212203110123102012310202032310302003002222103132133201"},
    {"W9XYZ <YW18FIFA> R-09",
     "00001100001010010011101110000000000101011010000101010110001111111010101010001",
     "0132101312123203021033110332032211023333011033101213031132230311132310323123330213221203300011020113201"},
    {"<YW18FIFA> KA1ABC",
     "00000010101101000010101011000100101011100011001010010000100111111010010001001",
     "0132103023333302120001233230233121023033013313000312000231213122312310032112130300112203200310103333201"},
    {"KA1ABC <YW18FIFA> -11",
     "10010101110001100101001000010000000101011010000101010110000111111010101000001",
     "0132212231302132331033110332032211023033011003101303322030212322032310032312120122112202231111213303201"},
    {"<YW18FIFA> KA1ABC R-17",
     "00000010101101000010101011000100101011100011001010010000101111111010100010001",
     "0132103023333302120001233230233121023333011333130010322121230222102310300003130223030112023110320323201"},
    {"<YW18FIFA> KA1ABC 73",
     "00000010101101000010101011000100101011100011001010010000100111111010010100001",
     "0132103023333302120001233230233121023033013203030103020312033203022310332000323130220133131222303223201"},
    {"CQ G4ABC/P IO91",
     "00000000000000000000000000100000010010000110000010110011010011111000010011010",
     "0132103311233031311022302333203301023133023322203112200102131313002310312112112121220123322233100123201"},
    {"G4ABC/P PA9XYZ JO22",
     "00001001000011000001011001101101101111011101011000101010000100010011010110010",
     "0132100211033122213100211120110211023010303232202212011031010123302310122300110303101103312312023213201"},
    {"PA9XYZ G4ABC/P RR73",
     "10110111101110101100010101000000010010000110000010110011010111111001110101010",
     "0132222123101020221022302333203301023033030212302131032022301112012310011332310333230000111231201303201"},
    {"K1ABC W9XYZ 579 WI",
     "00000100110111101111000110101000011000010100100111011100001011111101110001011",
     "0132102330001230012021012002331111023233130312112322202110032011302310132002313212321000021223221323201"},
    {"W9XYZ K1ABC R 589 MA",
     "00000110000101001001110111000000010011011110111100011010111101111101010101011",
     "0132102010330110121022211311130231023303133212031130132133222021212310313120131313210211333012132113201"},
    {"K1ABC KA0DEF 559 MO",
     "00000100110111101111000110101100101011100001000010001110100111111101011001011",
     "0132102330001230013001233133221221023033133012110133113003230220032310031312011130121302213211233113201"},
    {"TU; KA0DEF K1ABC R 569 MA",
     "11001010111000010000100011101000010011011110111100011010111001111101010101011",
     "0132300032223001112022211311130231023203133212100231213002133023222310312320112022331130013100011033201"},
    {"KA1ABC G3AAA 529 0013",
     "01001010111000110010100100001000010010000011101000110011000000000000001101011",
     "0132000032213300322022303200103311023111322112120203303202203133332310030311021130112021201212220323201"},
    {"TU; G3AAA K1ABC R 559 MA",
     "10000100100000111010001100110000010011011110111100011010110111111101010101011",
     "0132202321210333301022211311130231023033133212011212022201230213232310133213322330312132220030233123201"},
    {"CQ KH1/KH7Z",
     "00110010011000000000000000001000111100000110100011001110110000001001000001100",
     "0132123002233031322010002303321231023111032310311031322130232302102310021003020203302223120303233333201"},
    {"CQ PJ4/K1ABC",
     "01010110101100000000000110100011101000110001000111001010101000000000010001100",
     "0132012023233030011201023132320221023211323310331033030100012103102310121020301231201220312301322213201"},
    {"PJ4/K1ABC <W9XYZ>",
     "11110011000100000000000110100011101000110001000111001010101000000000011000100",
     "0132323110233030011201023132320221023211323000211031330002320200122310300111132313333100021033110223201"},
    {"<W9XYZ> PJ4/K1ABC RRR",
     "11110011000100000000000110100011101000110001000111001010101000000000010010100",
     "0132323110233030011201023132320221023211323330310302230133112211022310021230003112213202232113000223201"},
    {"PJ4/K1ABC <W9XYZ> 73",
     "11110011000100000000000110100011101000110001000111001010101000000000011110100",
     "0132323110233030011201023132320221023211323130332031200022333210132310221323202202230132302213322113201"},
    {"<W9XYZ> YW18FIFA",
     "11110011000100000000000000001110111011100011100111111010101100001001110000100",
     "0132323110233031323311233202300221023311030300311011011130110103112310021320202313311123302210233003201"},
    {"YW18FIFA <W9XYZ> RRR",
     "11110011000100000000000000001110111011100011100111111010101100001001111010100",
     "0132323110233031323311233202300221023311030030210322111001322112012310300001333112231221111330323003201"},
    {"<W9XYZ> YW18FIFA 73",
     "11110011000100000000000000001110111011100011100111111010101100001001110110100",
     "0132323110233031323311233202300221023311030230232011121110103113102310100112132202212111021030001333201"},
    {"CQ YW18FIFA",
     "00101111000100000000000000001110111011100011100111111010101100001001110001100",
     "0132131110233031323311233202300221023311030310200320213231113010312310033230231013321120021320213313201"},
    {"<KA1ABC> YW18FIFA RR73",
     "00101101001100000000000000001110111011100011100111111010101100001001110100100",
     "0132131213233031323311233202300221023311030200212300313000020211022310033133313000113301221021022123201"},
    {"CQ K5PTB EM13",
     "00000000000000000000000000100000010011101001111100101110100010000011011101001",
     "0132103311233031311022230111111221023121303113103203021302233231132310323101201113302322103322131303201"},
    {"K1ABC K5PTB -12",
     "00001001101111011110001101010000010011101001111100101110100111111010100111001",
     "0132100223021333231022230111111221023033011223131220220112203132222310231020200021331221201303223033201"},
    {"K5PTB K1ABC R-05",
     "00001001110100111110010111010000010011011110111100011010101111111010101110001",
     "0132100230211320131022211311130221023333011133100000203211101101332310200103201330213322132200201003201"},
    {"K1ABC K5PTB RR73",
     "00001001101111011110001101010000010011101001111100101110100111111001110101001",
     "0132100223021333231022230111111221023033030213100301312331122231202310131322112332232103230232230123201"},
    {"K1ABC K5PTB 73",
     "00001001101111011110001101010000010011101001111100101110100111111010010100001",
     "0132100223021333231022230111111221023033013203003032213320301201022310321111031001223020200112211323201"},
    {"CQ POTA K5PTB EM13",
     "00000000010011111110111011110000010011101001111100101110100010000011011101001",
     "0132103301011312101022230111111221023121303113003312230231201012012310320101203032330021133323100323201"},
    {"CQ DX K5PTB EM13",
     "00000000000000000100011011110000010011101001111100101110100010000011011101001",
     "0132103311232022101022230111111221023121303113032002113031320321312310212102133230231122302213302223201"},
    {"K1ABC/P K5PTB EM13",
     "00001001101111011110001101011000010011101001111100101110100010000011011101010",
     "0132100223021333232022230111111221023121303112221111002020200331012310000023101111130130102220203113201"},
    {"CQ N0ABC/R EN37",
     "00000000000000000000000000100000010100100100100111110110010010000101011001001",
     "0132103311233031311023032002302201023121233013012213333110332312122310331123003100310323102223313113201"},
    {"<PJ4/K1ABC> K5PTB R-12",
     "00000011010100101011000010100000010011101001111100101110101111111010100111001",
     "0132103100200231011022230111111221023333011223101021022302223303302310003120201220200103303322120303201"},
    {"HELLO WORLD",
     "00000000000010001011010101101001100000011011100110110001010100000010010000000",
     "0132103311130220212102010202203001023011313303222001020201333301302310022200330032010023333110202133201"},
};

std::vector<int> digits(const char* c)
{
    std::vector<int> v;
    for (; *c; ++c) v.push_back(*c - '0');
    return v;
}

QString s(const char* c) { return QString::fromLatin1(c); }

// The tones of the first captured FT8 message, spelled out.
const int kFt8CqTones[79] = {
    3,1,4,0,6,5,2,
    0,0,0,0,0,0,0,0,1,0,0,5,7,3,2,7,1,2,6,0,5,0,4,7,3,3,6,1,6,
    3,1,4,0,6,5,2,
    6,7,4,7,4,2,1,2,1,2,6,0,3,5,2,7,7,2,4,7,4,0,2,5,0,3,1,3,4,
    3,1,4,0,6,5,2};
} // namespace

int main()
{
    using E = Ft8TxEncoder;

    // FT8, standard message.
    Ft8TxEncoding e = E::parseToolOutput("FT8", "CQ K5PTB EM13", s(kFt8Cq));
    check(e.ok && e.tones.size() == 79, "FT8 CQ parses to 79 tones");
    check(e.message == "CQ K5PTB EM13" && e.i3 == 1 && e.n3 == -1 && e.typeName == "Standard msg",
          "FT8 CQ message and type (i3 1, no n3)");
    bool same = e.tones.size() == 79;
    for (int i = 0; same && i < 79; ++i) same = e.tones[i] == kFt8CqTones[i];
    check(same, "FT8 CQ tones are the Costas / data / Costas / data / Costas sequence");
    check(e.tones[0] == 3 && e.tones[6] == 2 && e.tones[36] == 3 && e.tones[72] == 3 && e.tones[78] == 2,
          "FT8 Costas 3140652 at 0, 36, 72");

    // Normalization of the request: case and spacing.
    e = E::parseToolOutput("FT8", "  k1abc   k5ptb rr73 ", s(kFt8Rr73));
    check(e.ok && e.message == "K1ABC K5PTB RR73", "request normalized (case, spaces) before comparing");

    // Free text and the type name.
    e = E::parseToolOutput("FT8", "TNX BOB 73 GL", s(kFt8Free));
    check(e.ok && e.i3 == 0 && e.n3 == 0 && e.typeName == "Free text", "free text is i3.n3 0.0");

    // Hashed call in angle brackets still round-trips as typed.
    e = E::parseToolOutput("FT8", "<PJ4/K1ABC> K5PTB R-12", s(kFt8Hashed));
    check(e.ok && e.message == "<PJ4/K1ABC> K5PTB R-12", "hashed call message");

    // FT4: ft8code's 77 bits -> the 103 tones (no ramp symbols).
    e = E::parseToolOutput("FT4", "CQ K5PTB EM13", s(kFt4Cq));
    check(e.ok && e.tones.size() == 103, "FT4 CQ parses to 103 tones");
    check(e.ok && e.tones[0] == 0 && e.tones[1] == 1 && e.tones[2] == 3 && e.tones[3] == 2 &&
              e.tones[99] == 3 && e.tones[100] == 2 && e.tones[101] == 0 && e.tones[102] == 1,
          "FT4 sync arrays 0132 first and 3201 last");
    bool inRange = true;
    for (int t : e.tones)
        if (t > 3) inRange = false;
    check(inRange, "FT4 tones are 0..3");

    // FT4 tones from the source bits: every golden message, symbol for symbol.
    {
        int bad = 0;
        for (const Ft4Golden& g : kFt4Golden)
            if (ft4Tones(digits(g.bits)) != digits(g.tones)) {
                ++bad;
                std::printf("      FT4 tones differ for \"%s\"\n", g.message);
            }
        check(sizeof(kFt4Golden) / sizeof(kFt4Golden[0]) >= 30 && bad == 0,
              "FT4 tones equal ft4code's for every golden message (30 or more)");
        check(ft4Tones(std::vector<int>(76, 0)).empty(), "FT4 tones: 76 bits refused");
        std::vector<int> two(77, 0);
        two[3] = 2;
        check(ft4Tones(two).empty(), "FT4 tones: a bit value of 2 refused");
        // CQ K5PTB EM13: ft4code prints the CRC of the scrambled bits.
        const std::vector<int> bits = digits(kFt4Golden[0].bits);
        check(ft4Crc14Bits(bits).size() == 14, "CRC-14 is 14 bits");
    }

    // The FT4 parse of ft8code's output: bits cross-checked against the printed type.
    const Ft4Golden* cq = nullptr;
    for (const Ft4Golden& g : kFt4Golden)
        if (QString::fromLatin1(g.message) == "CQ K5PTB EM13") cq = &g;
    e = E::parseToolOutput("FT4", "CQ K5PTB EM13", s(kFt4Cq));
    check(cq && e.ok && e.i3 == 1 && e.tones == digits(cq->tones),
          "FT4 CQ from ft8code output equals ft4code's tones");
    {
        QString bad = s(kFt4Cq);
        // flip an i3 bit (the last bit of the 77): the type no longer matches
        const int at = bad.indexOf("Source-encoded");
        const int nl = bad.indexOf('\n', at) + 1;
        const int last = bad.indexOf('\n', nl) - 1;
        bad[last] = bad[last] == QLatin1Char('1') ? QLatin1Char('0') : QLatin1Char('1');
        e = E::parseToolOutput("FT4", "CQ K5PTB EM13", bad);
        check(!e.ok && e.tones.empty(), "refused: FT4 message bits disagree with the printed i3");
        QString shortBits = s(kFt4Cq);
        shortBits.replace("\n0000000000", "\n000000000");
        e = E::parseToolOutput("FT4", "CQ K5PTB EM13", shortBits);
        check(!e.ok, "refused: FT4 76 message bits");
    }

    // Refusals.
    e = E::parseToolOutput("FT8", "K1ABC/QRP K5PTB -12", s(kFt8Qrp));
    check(!e.ok && e.tones.empty() && e.error.contains("K1ABC K5PTB -12"),
          "refused: the tool would send a different message (/QRP dropped)");
    e = E::parseToolOutput("FT8", "NOTAMESSAGE LONGWORD XXXXXXXXXXXXX", s(kFt8LongFree));
    check(!e.ok && e.tones.empty(), "refused: free text cut at 13 characters");
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", s(kFt8Rr73));
    check(!e.ok, "refused: output is for another message");
    e = E::parseToolOutput("FT4", "CQ K5PTB EM13", s(kFt8Cq));
    check(!e.ok, "refused: FT4 with no source bits in the output");
    {
        QString cut = s(kFt4Cq);
        cut.replace("3140652 00000000100573", "3140652 0000000010057");
        e = E::parseToolOutput("FT8", "CQ K5PTB EM13", cut);
        check(!e.ok, "refused: FT8 with 78 tones");
    }
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", "");
    check(!e.ok, "refused: empty output");
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", "garbage\nmore garbage\n");
    check(!e.ok, "refused: unparseable output");
    {
        QString broken = s(kFt8Cq);
        broken.replace("3140652 00000000", "3140652 0000000X");
        e = E::parseToolOutput("FT8", "CQ K5PTB EM13", broken);
        check(!e.ok, "refused: a non-digit in the tone line");
        QString nonBit = s(kFt4Cq);
        nonBit.replace("\n0000000000", "\n2000000000");
        e = E::parseToolOutput("FT4", "CQ K5PTB EM13", nonBit);
        check(!e.ok, "refused: FT4 message bit that is not 0 or 1");
    }
    e = E::parseToolOutput("JT65", "CQ K5PTB EM13", s(kFt8Cq));
    check(!e.ok, "refused: unknown mode");

    // encode() guards that need no tool.
    e = E::encode("FT8", "CQ K5PTB EM13", "/nonexistent/dir");
    check(!e.ok && e.error.contains("not found"), "refused: tool missing");
    e = E::encode("FT8", "", "/nonexistent/dir");
    check(!e.ok && e.error.contains("empty"), "refused: empty message");
    e = E::encode("FT8", "-T", "/nonexistent/dir");
    check(!e.ok, "refused: a message that looks like a tool option");
    e = E::encode("FT8", QString(40, QChar('A')), "/nonexistent/dir");
    check(!e.ok && e.error.contains("long"), "refused: over 37 characters");
    e = E::encode("FT8", QString::fromUtf8("CQ K5PTB \xc3\x89M13"), "/nonexistent/dir");
    check(!e.ok, "refused: non-ASCII");

    // Item 19: the in-process backend (Ft8Pack77), and the "both" mode against a fake ft8code.
    {
        e = E::encodeInternal("FT8", "cq  k5ptb em13");
        bool ok = e.ok && e.tones.size() == 79 && e.bits.size() == 77 && e.message == "CQ K5PTB EM13" && e.i3 == 1
                  && e.n3 == -1 && e.typeName == "Standard msg";
        for (int i = 0; ok && i < 79; ++i) ok = e.tones[i] == kFt8CqTones[i];
        check(ok, "internal FT8: CQ K5PTB EM13 gives ft8code's captured tones, type and echo");
        e = E::encodeInternal("FT4", "CQ K5PTB EM13");
        check(e.ok && e.tones == ft4Tones(digits("00000000000000000000000000100000010011101001111100101110100010000011011101001")),
              "internal FT4: the captured ft8code bits give Ft4Encode's tones");
        e = E::encodeInternal("FT8", "K1ABC/QRP K5PTB -12");
        check(!e.ok && e.error.contains("would send"), "internal: /QRP refused as ft8code refuses it");
        e = E::encodeInternal("FT8", "NOTAMESSAGE LONGWORD XXXXXXXXXXXXX");
        check(!e.ok, "internal: long free text refused");
        e = E::encodeInternal("FT8", "K1ABC W9XYZ 6A XX");
        check(!e.ok && e.error.contains("not well defined"),
              "internal: a message whose ft8code answer reads an unset Fortran variable is refused");
        e = E::encodeInternal("FT8", "CQ DX G4ABC/P");
        check(e.ok && e.message == "CQ DX G4ABC/P" && e.i3 == 0 && e.typeName == "Free text", "internal: CQ DX G4ABC/P is encoded as free text, as ft8code does (not flagged undefined)");
        e = E::encodeInternal("FT8", "QRZ PJ4/K1ABC");
        check(e.ok && e.i3 == 0 && e.typeName == "Free text", "internal: QRZ PJ4/K1ABC is encoded as free text, as ft8code does");
        e = E::encodeInternal("FT8", "-T");
        check(!e.ok, "internal: the same prechecks as ft8code (a leading dash)");
        e = E::encodeInternal("FT9", "CQ K5PTB EM13");
        check(!e.ok && e.error.contains("unknown mode"), "internal: unknown mode refused");

        check(E::backendFromName("") == Ft8EncoderBackend::Ft8code && E::backendFromName("x") == Ft8EncoderBackend::Ft8code
                  && E::backendFromName("internal") == Ft8EncoderBackend::Internal
                  && E::backendFromName("both") == Ft8EncoderBackend::Both
                  && E::backendName(Ft8EncoderBackend::Both) == "both" && E::backendName(Ft8EncoderBackend::Ft8code) == "ft8code",
              "backend names: ft8code is the default for anything unknown");
        e = E::encode("FT8", "CQ K5PTB EM13", "/nonexistent/dir");
        check(!e.ok && e.error.contains("not found"), "the default backend is still ft8code (it needs the tool)");
#ifdef Q_OS_WIN
        check(E::toolFileName() == "ft8code.exe", "Windows: the tool is ft8code.exe, as WSJT-X installs it");
#else
        check(E::toolFileName() == "ft8code", "the tool is ft8code");
#endif
        check(e.error.startsWith(E::toolFileName() + " not found"), "the refusal names the file it looked for");
        e = E::encode("FT8", "CQ K5PTB EM13", "/nonexistent/dir", Ft8EncoderBackend::Internal);
        check(e.ok && e.tones.size() == 79, "the internal backend needs no tool");
        e = E::encode("FT8", "CQ K5PTB EM13", "/nonexistent/dir", Ft8EncoderBackend::Both);
        check(!e.ok && e.error.contains("not found"), "both: a missing ft8code refuses (it is the reference)");

#ifndef Q_OS_WIN
        // A fake ft8code that prints a file next to it.
        QTemporaryDir fake;
        auto setup = [&](const QString& output) {
            QFile script(fake.filePath("ft8code"));
            if (!script.open(QIODevice::WriteOnly)) return false;
            script.write("#!/bin/sh\ncat \"$(dirname \"$0\")/out.txt\"\n");
            script.close();
            script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
            QFile out(fake.filePath("out.txt"));
            if (!out.open(QIODevice::WriteOnly)) return false;
            out.write(output.toLatin1());
            return true;
        };
        const QString real = s(kFt4Cq);   // a complete ft8code run: the table, the 77 bits, the tones
        check(fake.isValid() && setup(real), "fake ft8code set up");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path(), Ft8EncoderBackend::Both);
        check(e.ok && e.bits.size() == 77 && e.tones.size() == 79, "both: agreeing encoders succeed");
        e = E::encode("FT4", "CQ K5PTB EM13", fake.path(), Ft8EncoderBackend::Both);
        check(e.ok && e.tones.size() == 103, "both, FT4: agreeing encoders succeed");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path());
        check(e.ok && e.bits.size() == 77, "default backend through the fake tool succeeds, and keeps the bits");

        QString wrongTone = real;
        const int symRow = wrongTone.lastIndexOf("3140652 ");
        wrongTone[symRow + 8] = wrongTone[symRow + 8] == QLatin1Char('0') ? QLatin1Char('1') : QLatin1Char('0');
        check(setup(wrongTone), "fake ft8code with one tone changed");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path(), Ft8EncoderBackend::Both);
        check(!e.ok && e.tones.empty() && e.error.contains("disagree") && e.error.contains("tones"),
              "both: a changed tone is refused");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path());
        check(e.ok, "the default backend trusts ft8code (no comparison)");

        QString wrongBit = real;
        const int bitRow = wrongBit.indexOf("77 bits:\n") + 9;
        wrongBit[bitRow + 76] = wrongBit[bitRow + 76] == QLatin1Char('1') ? QLatin1Char('0') : QLatin1Char('1');
        check(setup(wrongBit), "fake ft8code with one message bit changed");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path(), Ft8EncoderBackend::Both);
        check(!e.ok && e.error.contains("disagree") && e.error.contains("bits"), "both: a changed message bit is refused");

        QString wrongType = real;
        wrongType.replace("Standard msg", "Nonstandard call");
        check(setup(wrongType), "fake ft8code with another type name");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path(), Ft8EncoderBackend::Both);
        check(!e.ok && e.error.contains("type name"), "both: a changed type name is refused");

        check(setup(kFt8Cq), "fake ft8code that printed no bits (an old capture)");
        e = E::encode("FT8", "CQ K5PTB EM13", fake.path(), Ft8EncoderBackend::Both);
        check(!e.ok && e.error.contains("no message bits"), "both: nothing to compare against is a refusal");
#endif
    }

    // Live run of the real tools. Without ft8code, and nothing failed, the test exits 77 (ctest: skipped; RFC #8044).
    // (ft4code is not part of a WSJT-X install, so its absence alone is not a skip.)
    bool skippedWsjtx = false;
    const QString dir = QDir::homePath() + "/wsjtx/build-jt9";
    if (!QFileInfo(dir + "/ft8code").isExecutable()) {
        std::printf("SKIP: ft8code not in %s; live run not checked\n", qPrintable(dir));
        skippedWsjtx = true;
    } else {
        e = E::encode("FT8", "CQ K5PTB EM13", dir);
        same = e.ok && e.tones.size() == 79;
        for (int i = 0; same && i < 79; ++i) same = e.tones[i] == kFt8CqTones[i];
        check(same, "live ft8code: CQ K5PTB EM13 gives the captured tones");
        e = E::encode("FT4", "CQ K5PTB EM13", dir);
        check(e.ok && e.tones.size() == 103 && e.i3 == 1, "live ft8code, FT4: 103 tones, i3 1");
        e = E::encode("FT8", "k1abc  k5ptb -12", dir);
        check(e.ok && e.message == "K1ABC K5PTB -12", "live ft8code: normalized message");
        e = E::encode("FT8", "K1ABC/QRP K5PTB -12", dir);
        check(!e.ok, "live ft8code: /QRP refused");
        e = E::encode("FT4", "K1ABC/QRP K5PTB -12", dir);
        check(!e.ok, "live ft8code, FT4: /QRP refused");
        e = E::encode("FT8", "NOTAMESSAGE LONGWORD XXXXXXXXXXXXX", dir);
        check(!e.ok, "live ft8code: long free text refused");
        e = E::encode("FT8", "TNX BOB 73 GL", dir);
        check(e.ok && e.i3 == 0 && e.n3 == 0, "live ft8code: free text");
        e = E::encode("FT8", QString(37, QChar('A')), dir);
        check(!e.ok, "live ft8code: a 37-character message is refused, not misparsed");

        // Every golden message through encode(), against a live ft4code when it is built.
        if (!QFileInfo(dir + "/ft4code").isExecutable()) {
            std::printf("SKIP: ft4code not in %s; golden table only\n", qPrintable(dir));
        } else {
            int bad = 0;
            for (const Ft4Golden& g : kFt4Golden) {
                e = E::encode("FT4", g.message, dir);
                if (!e.ok || e.tones != digits(g.tones)) {
                    ++bad;
                    std::printf("      live FT4 encode differs for \"%s\"\n", g.message);
                }
            }
            check(bad == 0, "live: encode(FT4) equals the golden ft4code tones for every message");
        }
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : (skippedWsjtx ? 77 : 0);
}
