const DIM: usize = 768;

fn vec_axis(axis: usize, value: i16) -> [i16; DIM] {
    std::array::from_fn(|i| if i == axis { value } else { 0 })
}

fn sim(a: &[i16; DIM], b: &[i16; DIM]) -> i64 {
    a.iter()
        .zip(b.iter())
        .map(|(&x, &y)| i64::from(x) * i64::from(y))
        .sum()
}

fn main() {
    let v0 = vec_axis(0, 2);
    let v1 = vec_axis(0, 3);
    let v2 = vec_axis(1, 3);
    let axis_dot = sim(&v0, &v1);
    let axis_orth = sim(&v0, &v2);
    let is_pos = 0 <= axis_dot;
    println!("{}", axis_dot);
    println!("{}", axis_orth);
    println!("{}", is_pos);
}
