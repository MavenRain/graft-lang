DIM = 768


def atom(i):
    return ("atom", i)


def node(left, right):
    return ("node", left, right)


def code_norm(c):
    if c[0] == "atom":
        return (c[1],)
    return code_norm(c[1]) + code_norm(c[2])


def embed(c):
    h = 14695981039346656037
    for tok in code_norm(c):
        h = ((h ^ (tok + 1)) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    v = [0] * DIM
    for i in range(DIM):
        h = ((h ^ (i + 1)) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
        v[i] = ((h >> 48) & 0xFFFF) - 32768
    return v


def sim(a, b):
    return sum(x * y for x, y in zip(a, b))


a0, a1, a2 = atom(0), atom(1), atom(2)
seq_left = node(node(a0, a1), a2)
seq_right = node(a0, node(a1, a2))

assert code_norm(seq_left) == code_norm(seq_right)
assert embed(seq_left) == embed(seq_right)

self_ge = sim(embed(seq_left), embed(seq_right)) <= sim(embed(seq_right), embed(seq_right))
assert self_ge
print(self_ge)
