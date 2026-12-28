#include "MercuryResponse.h"

MercuryResponse::MercuryResponse(std::vector<uint8_t> &data)
{
    this->mercuryHeader = {};
    this->flags = 0;
    this->sequenceId = 0;
    this->parseResponse(data);
}

MercuryResponse::~MercuryResponse() {
}

// Structure: [Sequence size] [SequenceId] [Flags] [Parts number]
// [Header size] [Header] [Parts (size + data)]
// Spotivita: every size is compared with what came. A damaged answer has no
// parts, like a refused one.
void MercuryResponse::parseResponse(std::vector<uint8_t> &data)
{
    if (data.size() >= 10) this->sequenceId = hton64(extract<uint64_t>(data, 2));

    size_t pos = 13;   // past the number of parts
    auto nextPart = [&](std::vector<uint8_t> *part) {
        if (data.size() < pos + 2) return false;
        const size_t size = ntohs(extract<uint16_t>(data, pos));
        if (data.size() - pos - 2 < size) return false;
        part->assign(data.begin() + pos + 2, data.begin() + pos + 2 + size);
        pos += 2 + size;
        return true;
    };

    std::vector<uint8_t> headerBytes;
    if (!nextPart(&headerBytes)) return;
    while (pos < data.size())
    {
        std::vector<uint8_t> part;
        if (!nextPart(&part))
        {
            this->parts.clear();
            return;
        }
        this->parts.push_back(std::move(part));
    }

    pb_release(Header_fields, &this->mercuryHeader);
    pbDecode(this->mercuryHeader, Header_fields, headerBytes);
}
