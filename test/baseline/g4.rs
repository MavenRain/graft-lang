const DIM: usize = 768;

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

fn embed_norm(tokens: &[usize]) -> [i16; DIM] {
    let seed = tokens.iter().fold(14695981039346656037u64, |h, &tok| {
        (h ^ (tok as u64 + 1)).wrapping_mul(1099511628211)
    });
    let mut state = seed;
    std::array::from_fn(|i| {
        state = (state ^ (i as u64 + 1)).wrapping_mul(1099511628211);
        (((state >> 48) & 0xFFFF) as i32 - 32768) as i16
    })
}

fn sim(a: &[i16; DIM], b: &[i16; DIM]) -> i64 {
    a.iter()
        .zip(b.iter())
        .map(|(&x, &y)| i64::from(x) * i64::from(y))
        .sum()
}

fn splice(phi: usize, orig: &Code, snip: &Code) -> Code {
    let no = norm(orig);
    let ns = norm(snip);
    let start = phi.min(no.len());
    let end = start.saturating_add(1).min(no.len());
    rebuild(&[&no[..start], &ns[..], &no[end..]].concat())
}

fn retrieve(k: usize, query: &Code, cb: &[Code]) -> Vec<Code> {
    let qv = embed_norm(&norm(query));
    let mut scored: Vec<(i64, Vec<usize>, Code)> = cb
        .iter()
        .map(|c| {
            let n = norm(c);
            let s = sim(&qv, &embed_norm(&n));
            (s, n, c.clone())
        })
        .collect();
    scored.sort_by(|a, b| b.0.cmp(&a.0).then_with(|| a.1.cmp(&b.1)));
    scored.into_iter().take(k).map(|(_, _, c)| c).collect()
}

fn rewrite(k: usize, query: &Code, phi: usize, snip: &Code, cb: &[Code]) -> Vec<Code> {
    let hits: Vec<Vec<usize>> = retrieve(k, query, cb).iter().map(norm).collect();
    cb.iter()
        .map(|c| {
            if hits.contains(&norm(c)) {
                splice(phi, c, snip)
            } else {
                c.clone()
            }
        })
        .collect()
}

fn mu_range(cb: &[Code]) -> Vec<Vec<usize>> {
    cb.iter().map(norm).collect()
}

fn rewrite_meaning(
    k: usize,
    q_mean: &[usize],
    phi: usize,
    snip: &Code,
    ms: &[Vec<usize>],
) -> Vec<Vec<usize>> {
    let cb: Vec<Code> = ms.iter().map(|m| rebuild(m)).collect();
    mu_range(&rewrite(k, &rebuild(q_mean), phi, snip, &cb))
}

fn main() {
    let seq_left = node(node(atom(0), atom(1)), atom(2));
    let seq_right = node(atom(0), node(atom(1), atom(2)));
    let seq_swap = node(atom(0), node(atom(2), atom(1)));
    let seq_alt = node(atom(3), atom(4));
    let snip = atom(3);
    let cb = vec![seq_alt, seq_swap, seq_right.clone()];

    let top1 = retrieve(1, &seq_left, &cb);
    assert_eq!(top1, vec![seq_right]);
    let rw_cb = rewrite(1, &seq_left, 1, &snip, &cb);
    assert_eq!(
        mu_range(&rw_cb),
        rewrite_meaning(1, &norm(&seq_left), 1, &snip, &mu_range(&cb))
    );
    println!("{}", top1.len());
}
