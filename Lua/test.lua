local bp = require 'bp'

local function repr(obj)
    if type(obj) == 'table' then
        local ret = {}
        for k,v in pairs(obj) do table.insert(ret, ("%s=%s"):format(k, repr(v))) end
        return ("{%s}"):format(table.concat(ret,","))
    elseif type(obj) == 'string' then
        return string.format("%q", obj)
    else
        return tostring(obj)
    end
end

print("Matching:")
print(bp.match(".", "ABC"))
print(bp.match(".", "ABC", 2))
print(bp.match(".", "ABC", 3))
print(bp.match(".", "ABC", 4) or "no match")
print(bp.match(".", "ABC", 5) or "no match")

for m in bp.matches("(*`a-z) => '(@0)'", "one two  three") do
    print(repr(m))
end

print(("Replacing: %q (%d replacements)"):format(bp.replace("+`a-z", "(@0)", "one two  three")))


print("Captures:")
local m = bp.match("@first=+`a-z _ @second=(+`a-z => 'XX@0XX') _ @=+`a-z _ @last=+`a-z", "one two three four")
print(repr(m))

local m = bp.match("@dup=+`a-z _ @dup=+`a-z _ @two=(@a=+`a-z _ @b=+`a-z)", "one two three four")
print(repr(m))


print("Testing tags:")
local m = bp.match([[(
    assign: @name=id _ "=" _ @value=int
    call: @fn=id "()"
    *(@=assign / @=call) % "; "
)]], "x = 5; f()")
assert(m[1].__tag == "assign" and tostring(m[1].name) == "x" and tostring(m[1].value) == "5")
assert(m[1].name.__tag == "id")
assert(m[2].__tag == "call" and tostring(m[2].fn) == "f")
local m = bp.match('@x="a"', "a")
assert(tostring(m.x) == "a" and m.x.__tag == nil)
local m = bp.match("pair: @k=id `= @v=id; pair _ @p=pair", "a=b c=d")
assert(m.k == nil and m.p.__tag == "pair" and tostring(m.p.k) == "c" and tostring(m.p.v) == "d")
local m = bp.match("@=id", "abc")
assert(m.__tag == nil and m[1].__tag == "id" and m[1][1] == nil)

print("Testing replacement errors:")
assert(not pcall(bp.replace, "@x=id", "@y", "abc"))
assert(bp.replace("@x=id", "<@x>", "abc") == "<abc>")

print("Testing parse errors:")
local ok, msg = pcall(function()
    bp.match(".;//;;; wtf", "xxx")
end)
if not ok then print(("Successfully got parse error: \"%s\"\n"):format(msg)) end

print("Testing builtins:")
print(bp.match("parens", "...(foo())..."))


print("Testing pat objects")
local pat = bp.compile("+`a-z")
print(pat)
print(pat:match("...foo..."))
print(pat:match("...baz..."))
print(pat:replace("{@0}", "...baz..."))

for m in pat:matches("hello world") do
    print(m)
end


local ok, err = pcall(function()
    bp.match("nonexistent", "xxx")
end)
assert(not ok)
print("(Successfully caught pattern matching error)")
