// The phone finds the console some other way in this test.
#pragma once
typedef void *DNSServiceRef;
typedef int TXTRecordRef;
inline void TXTRecordCreate(TXTRecordRef *, int, void *) {}
inline void TXTRecordSetValue(TXTRecordRef *, const char *, int, const char *) {}
inline int TXTRecordGetLength(TXTRecordRef *) { return 0; }
inline const void *TXTRecordGetBytesPtr(TXTRecordRef *) { return nullptr; }
template <class... Any>
void DNSServiceRegister(Any...) {}
inline void TXTRecordDeallocate(TXTRecordRef *) {}
