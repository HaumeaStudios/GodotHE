# Values and types that generated native code has to handle as the virtual machine does.

const INTS: Array[int] = [0, 1, -1, 7, -8, 63, 9223372036854775807, -9223372036854775807]
const FLOATS: Array[float] = [0.0, -0.0, 1.5, -2.25, 1e300, 1e-300, INF, -INF]

var member := 3
var total := 0.0


func ints(a: int, b: int) -> String:
	var s := str(a + b, " ", a - b, " ", a * b, " ", a & b, " ", a | b, " ", a ^ b, " ", ~a, " ", -a)
	s += str(" ", a == b, a != b, a < b, a <= b, a > b, a >= b, a and b, a or b, not a)
	if b > 0:
		s += str(" ", a / b, " ", a % b)
	if a >= 0 and b >= 0 and b < 64:
		s += str(" ", a >> b, " ", (a & 0xff) << (b & 31))
	return s


func floats(a: float, b: float) -> String:
	var s := str(a + b, " ", a - b, " ", a * b, " ", -a)
	s += str(" ", a == b, a != b, a < b, a <= b, a > b, a >= b, a and b, a or b, not a)
	if b != 0.0:
		s += str(" ", a / b)
	return s


func mixed(a: int, b: float) -> String:
	return str(a + b, " ", b - a, " ", a * b, " ", a < b, b >= a, a == b, " ", a / (b + 1.0))


func untyped(a, b):
	var out = [a + b, a - b, a * b, a == b, a != b, a < b, a <= b, a > b, a >= b, -a, not a]
	if b:
		out.append(a / b)
	var c = a
	c += b
	c = c * 2
	out.append(c)
	return out


func bools(a: bool, b: bool) -> String:
	return str(a == b, a != b, a and b, a or b, not a, a < b)


func vectors(a: Vector2, b: Vector2, f: float) -> String:
	a = a + b * f - f * a
	a.x += b.y
	a *= b
	var c := Vector3(a.x, b.y, f)
	c = c * 2.5 + c * c - Vector3.ONE
	return "%s %s %s" % [a, c, c.z]


func loops() -> String:
	var out := ""
	for i in 3:
		out += str(i)
	for i in range(5, -5, -3):
		out += str(",", i)
	for i in range(0, 0):
		out += "never"
	for i in range(3, 10, 4):
		if i == 7:
			break
		out += str(",", i)
	var n := 5
	while n > 0:
		n -= 1
		if n == 2:
			continue
		member += n
		total += n * 0.5
	return out + str(" ", member, " ", total)


func reuse():
	var x = 1
	x = "text"
	x = x + "!"
	x = 2.5
	x = x + 1
	x = [x]
	x = null
	x = Vector2(1, 2)
	x = x + x
	x = true
	return x


func defaults(a: int, b := 2 * 3, c := "x" + "y") -> String:
	return str(a * b, c)


func packed() -> int:
	var values := PackedInt32Array()
	values.resize(10)
	for i in values.size():
		values[i] = i * i
	var sum := 0
	for i in range(values.size() - 1, -1, -1):
		sum += values[i]
	return sum


func convert(a: float) -> float:
	var b: int = 3
	var c: float = b
	return c + a


signal go

func waits() -> void:
	var sum := 0
	for i in 3:
		sum += i * 2
		await go
		sum += 1
	print("awaited ", sum)


func test():
	for a in INTS:
		for b in INTS:
			print(ints(a, b))
	for a in FLOATS:
		for b in FLOATS:
			print(floats(a, b))
		for b in INTS:
			print(mixed(b, a))
	for a in [3, -2, 0.5, -0.0, 0]:
		for b in [2, 0, 1.25]:
			print(untyped(a, b))
	for a in [false, true]:
		for b in [false, true]:
			print(bools(a, b))
	print(vectors(Vector2(1, -2.5), Vector2(0.1, 3), 0.7))
	print(loops())
	print(loops())
	print(reuse())
	print(defaults(2), defaults(2, 5), defaults(2, 5, "z"))
	print(packed())
	print(convert(0.25))
	waits()
	for i in 3:
		go.emit()
