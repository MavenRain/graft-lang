DIM = 768


def vec_axis(axis, value):
    v = [0] * DIM
    if 0 <= axis < DIM:
        v[axis] = max(-32768, min(32767, value))
    return v


def sim(a, b):
    return sum(x * y for x, y in zip(a, b))


v0 = vec_axis(0, 2)
v1 = vec_axis(0, 3)
v2 = vec_axis(1, 3)
axis_dot = sim(v0, v1)
axis_orth = sim(v0, v2)
is_pos = 0 <= axis_dot

print(axis_dot)
print(axis_orth)
print(is_pos)
