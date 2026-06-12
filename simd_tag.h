// from 
// https://github.com/efficient/cuckoofilter/blob/master/src/bitsutil.h

// inspired from
// http://www-graphics.stanford.edu/~seander/bithacks.html#ZeroInWord


#define haszero8(x) (((x)-0x0101010101010101ULL) & (~(x)) & 0x8080808080808080ULL)
#define hasvalue8(x, n) (haszero8((x) ^ (0x0101010101010101ULL * (uint64_t)(n))))


#define haszero16(x) \
  (((x)-0x0001000100010001ULL) & (~(x)) & 0x8000800080008000ULL)
#define hasvalue16(x, n) (haszero16((x) ^ (0x0001000100010001ULL * (n))))
