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

fn embed(c: &Code) -> [i16; DIM] {
    let seed = norm(c).iter().fold(14695981039346656037u64, |h, &tok| {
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

fn main() {
    let seq_left = node(node(atom(0), atom(1)), atom(2));
    let seq_right = node(atom(0), node(atom(1), atom(2)));
    assert_eq!(norm(&seq_left), norm(&seq_right));
    let e_left = embed(&seq_left);
    let e_right = embed(&seq_right);
    assert_eq!(e_left, e_right);
    let self_ge = sim(&e_left, &e_right) <= sim(&e_right, &e_right);
    assert!(self_ge);
    println!("{}", self_ge);
}
