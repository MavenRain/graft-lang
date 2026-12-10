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


def code_on(phi, snip, c):
    ns = code_norm(snip)
    nc = code_norm(c)
    return nc[phi : phi + len(ns)]


def code_off(phi, snip, c):
    ns = code_norm(snip)
    nc = code_norm(c)
    return nc[:phi] + nc[phi + len(ns) :]


def splice(phi, orig, snip):
    no = code_norm(orig)
    ns = code_norm(snip)
    return rebuild(no[:phi] + ns + no[phi + 1 :])


def apply(phi, orig, snip, cand):
    if cand is not None:
        if code_on(phi, snip, cand) == code_norm(snip) and code_off(phi, snip, cand) == code_off(phi, atom(0), orig):
            return cand
    return splice(phi, orig, snip)


a0, a1, a2, a3, a4 = atom(0), atom(1), atom(2), atom(3), atom(4)
phi = 1
orig = node(a0, node(a1, a2))
snip = a3
good_cand = node(node(a0, a3), a2)
bad_cand = node(a4, node(a3, a2))

filled_splice = apply(phi, orig, snip, None)
filled_good = apply(phi, orig, snip, good_cand)
filled_bad = apply(phi, orig, snip, bad_cand)

assert code_on(phi, snip, filled_good) == code_norm(snip)
assert code_off(phi, snip, filled_good) == code_off(phi, atom(0), orig)
assert code_on(phi, snip, filled_bad) == code_norm(snip)
assert code_off(phi, snip, filled_bad) == code_off(phi, atom(0), orig)
assert filled_bad == filled_splice
assert code_norm(filled_good) == code_norm(filled_splice)

print(filled_good)
print(filled_bad)
