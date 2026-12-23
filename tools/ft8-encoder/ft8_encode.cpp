// Packs FT8/FT4 messages as the transmitter does, for compare.py: one message per input line, and for each a line of
// i3, n3 (when i3 is 0), type name, text as received, 77 bits, 79 FT8 tones and 103 FT4 tones, tab separated.
// "undefined" when WSJT-X's own answer would depend on a variable that it never set.
#include "models/Ft4Encode.h"
#include "models/Ft8Pack77.h"

#include <iostream>
#include <string>

using namespace AetherSDR;

namespace {

std::string digits(const std::vector<int>& values)
{
    std::string s;
    for (int v : values) { s += char('0' + v); }
    return s;
}

} // namespace

int main()
{
    std::string message;
    while (std::getline(std::cin, message)) {
        const Ft8Pack77Result r = ft8Pack77(message);
        if (r.undefined) {
            std::cout << "undefined\n";
            continue;
        }
        std::cout << r.i3 << '\t' << (r.i3 == 0 ? std::to_string(r.n3) : std::string()) << '\t' << ft8Pack77TypeName(r.i3, r.n3)
                  << '\t' << r.echo << '\t' << digits(r.bits) << '\t' << digits(r.tones) << '\t' << digits(ft4Tones(r.bits)) << '\n';
    }
    return 0;
}
