def lfsr32(seed):
    state = seed
    while True:
        state_last = state
        bit = ((state >> 31) ^ (state >> 30) ^ (state >> 29) ^ (state >> 9)) & 1
        state = ((state << 1) | bit) & 0xFFFFFFFF
        yield state_last

seed = 0xACE12345
gen = lfsr32(seed)

for i in range(5000):
    print(f"{i:4d}: 0x{next(gen) & 0xffff:04x}")
