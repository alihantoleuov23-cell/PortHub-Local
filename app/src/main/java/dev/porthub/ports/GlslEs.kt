package dev.porthub.ports

/**
 * Makes LÖVE shader code written for desktop OpenGL compile under OpenGL ES 2 (GLSL ES 1.00), which is what
 * LÖVE uses on Android. Desktop drivers accept a few things ES doesn't:
 *
 * - float literals with an `f` suffix (`1.0f`, `.5f`, `2f`);
 * - whole numbers where a float is needed (`1 - x`, `vec4(0,0,0,a)`): ES has no implicit int -> float;
 * - initial values on uniforms (`extern float density = 25;`);
 * - `int(a == b)` used as a 0/1 factor in float maths.
 *
 * Lines that work with ints (`int` declarations, `for` loops, `ivec`) and array indices are left alone.
 */
object GlslEs {
    private val floatSuffix = Regex("""(\d*\.\d+|\d+\.)[fF]\b""")
    private val intSuffix = Regex("""\b(\d+)[fF]\b""")
    private val uniformInit = Regex("""(extern\s+\w+\s+\w+)\s*=\s*[^;]+;""")
    private val boolFactor = Regex("""\bint\((\w+\s*==)""")
    private val intLine = Regex("""\bint\b|\bfor\s*\(|\bivec""")
    // A whole number that isn't part of a name, a float, or the exponent of 1.0e-10.
    private val intLiteral = Regex("""(?<![\w.])(?<![eE]-)(?<![eE]\+)\d+(?![\w.])""")

    fun fix(code: String): String {
        var s = code.replace(floatSuffix, "$1").replace(intSuffix, "$1.0")
        s = s.split('\n').joinToString("\n") { line ->
            val codePart = line.substringBefore("//")
            if (intLine.containsMatchIn(codePart)) line
            else intLiteral.replace(line) { m ->
                val before = line.substring(0, m.range.first)
                // Inside [...] it's an array index, which must stay an int.
                if (before.count { it == '[' } > before.count { it == ']' }) m.value else m.value + ".0"
            }
        }
        return s.replace(uniformInit, "$1;").replace(boolFactor, "float($1")
    }
}
