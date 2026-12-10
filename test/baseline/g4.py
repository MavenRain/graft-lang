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


def top_k(k, score_fn, entries):
    ranked = sorted(entries, key=lambda c: (-score_fn(c), code_norm(c)))
    return ranked[:k]


def retrieve(k, query, cb):
    qv = embed_norm(code_norm(query))
    return top_k(k, lambda c: sim(qv, embed_norm(code_norm(c))), cb)


def rewrite(k, query, phi, proposal, cb):
    hits = {code_norm(c) for c in retrieve(k, query, cb)}
    return [splice(phi, c, proposal(c)) if code_norm(c) in hits else c for c in cb]


def mu_range(cb):
    return [code_norm(c) for c in cb]


def rewrite_meaning(k, q_mean, phi, proposal, ms):
    cb = [rebuild(m) for m in ms]
    return mu_range(rewrite(k, rebuild(q_mean), phi, proposal, cb))


a0, a1, a2, a3, a4 = atom(0), atom(1), atom(2), atom(3), atom(4)
seq_left = node(node(a0, a1), a2)
seq_right = node(a0, node(a1, a2))
seq_swap = node(a0, node(a2, a1))
seq_alt = node(a3, a4)
phi = 1
cb = [seq_alt, seq_swap, seq_right]

top1 = retrieve(1, seq_left, cb)
assert top1 == [seq_right]
rw_cb = rewrite(1, seq_left, phi, lambda _: a3, cb)
assert mu_range(rw_cb) == rewrite_meaning(1, code_norm(seq_left), phi, lambda _: a3, mu_range(cb))

print(len(top1))
