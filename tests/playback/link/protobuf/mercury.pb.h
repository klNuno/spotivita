// Stand-in for the generated header: MercuryManager only fills and encodes it.
#pragma once
#include <string>

struct Header {
    std::string uri;
    std::string method;
    bool has_uri;
    bool has_method;
};
#define Header_fields nullptr
