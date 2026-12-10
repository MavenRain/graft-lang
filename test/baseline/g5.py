DIM = 768


def atom(i):
    return ("atom", i)


def node(left, right):
    return ("node", left, right)


def code_norm(c):
    if c[0] == "atom":
        return (c[1],)
    return code_norm(c[1]) + code_norm(c[2])


def rebuild(tokens):
    if len(tokens) == 1:
        return atom(tokens[0])
    return node(atom(tokens[0]), rebuild(tokens[1:]))


def embed_norm(norm):
    h = 14695981039346656037
    for tok in norm:
        h = ((h ^ (tok + 1)) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    v = [0] * DIM
    for i in range(DIM):
        h = ((h ^ (i + 1)) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
        v[i] = ((h >> 48) & 0xFFFF) - 32768
    return v


def sim(a, b):
    return sum(x * y for x, y in zip(a, b))


def splice(phi, orig, snip):
    no = code_norm(orig)
    ns = code_norm(snip)
    return rebuild(no[:phi] + ns + no[phi + 1 :])


def retrieve(k, query, cb):
    qv = embed_norm(code_norm(query))
    ranked = sorted(cb, key=lambda c: (-sim(qv, embed_norm(code_norm(c))), code_norm(c)))
    return ranked[:k]


def rewrite(k, query, phi, proposal, cb):
    hits = {code_norm(c) for c in retrieve(k, query, cb)}
    return [splice(phi, c, proposal(c)) if code_norm(c) in hits else c for c in cb]


a0, a1, a2, a3, a4 = atom(0), atom(1), atom(2), atom(3), atom(4)
seq_left = node(node(a0, a1), a2)
seq_right = node(a0, node(a1, a2))
seq_swap = node(a0, node(a2, a1))
seq_alt = node(a3, a4)
phi = 1
cb = [seq_alt, seq_swap, seq_right]
rw_cb = rewrite(1, seq_left, phi, lambda _: a3, cb)

cb_count = len(cb)
top_count = len(retrieve(2, seq_left, cb))
rw_count = len(rw_cb)
assert rw_count == cb_count

print(cb_count)
print(top_count)
print(rw_count)
