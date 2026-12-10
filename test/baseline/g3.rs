#[derive(Clone, Debug, PartialEq, Eq)]
enum Code {
    Atom(usize),
    Node(Box<Code>, Box<Code>),
}

fn atom(i: usize) -> Code {
    Code::Atom(i)
}

fn node(left: Code, right: Code) -> Code {
    Code::Node(Box::new(left), Box::new(right))
}

fn norm(c: &Code) -> Vec<usize> {
    match c {
        Code::Atom(i) => vec![*i],
        Code::Node(l, r) => [norm(l), norm(r)].concat(),
    }
}

fn rebuild(tokens: &[usize]) -> Code {
    match tokens {
        [] => atom(0),
        [only] => atom(*only),
        [head, rest @ ..] => node(atom(*head), rebuild(rest)),
    }
}

fn code_on(phi: usize, snip: &Code, c: &Code) -> Vec<usize> {
    let ns = norm(snip);
    let nc = norm(c);
    let start = phi.min(nc.len());
    let end = start.saturating_add(ns.len()).min(nc.len());
    nc[start..end].to_vec()
}

fn code_off(phi: usize, snip_len: usize, c: &Code) -> Vec<usize> {
    let nc = norm(c);
    let start = phi.min(nc.len());
    let end = start.saturating_add(snip_len).min(nc.len());
    [&nc[..start], &nc[end..]].concat()
}

fn splice(phi: usize, orig: &Code, snip: &Code) -> Code {
    let no = norm(orig);
    let ns = norm(snip);
    let start = phi.min(no.len());
    let end = start.saturating_add(1).min(no.len());
    rebuild(&[&no[..start], &ns[..], &no[end..]].concat())
}

fn apply(phi: usize, orig: &Code, snip: &Code, cand: Option<&Code>) -> Code {
    let ns = norm(snip);
    cand.filter(|c| {
        code_on(phi, snip, c) == ns && code_off(phi, ns.len(), c) == code_off(phi, 1, orig)
    })
    .cloned()
    .unwrap_or_else(|| splice(phi, orig, snip))
}

fn main() {
    let phi = 1usize;
    let orig = node(atom(0), node(atom(1), atom(2)));
    let snip = atom(3);
    let good_cand = node(node(atom(0), atom(3)), atom(2));
    let bad_cand = node(atom(4), node(atom(3), atom(2)));

    let filled_splice = apply(phi, &orig, &snip, None);
    let filled_good = apply(phi, &orig, &snip, Some(&good_cand));
    let filled_bad = apply(phi, &orig, &snip, Some(&bad_cand));

    let ns = norm(&snip);
    assert_eq!(code_on(phi, &snip, &filled_good), ns);
    assert_eq!(
        code_off(phi, ns.len(), &filled_good),
        code_off(phi, 1, &orig)
    );
    assert_eq!(code_on(phi, &snip, &filled_bad), ns);
    assert_eq!(
        code_off(phi, ns.len(), &filled_bad),
        code_off(phi, 1, &orig)
    );
    assert_eq!(filled_bad, filled_splice);
    assert_eq!(norm(&filled_good), norm(&filled_splice));

    println!("{:?}", filled_good);
    println!("{:?}", filled_bad);
}
