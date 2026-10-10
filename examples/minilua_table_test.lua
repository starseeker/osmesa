-- SPDX-License-Identifier: MIT
-- Numeric keys outside the array-index range retain their exact hash identity.
local keys = {
  -1/0, -1e300, -4294967296, -2147483649, -2147483648,
  -2147483647.5, -1.5, -1, -0.0, 1, 1.5,
  2147483646.5, 2147483647, 2147483647.5, 2147483648,
  4294967295, 4294967296, 1e300, 1/0
}
local t = {}
for i, key in ipairs(keys) do t[key] = "key " .. i end
for i, key in ipairs(keys) do assert(t[key] == "key " .. i) end

-- Grow both table parts, then traverse using returned numeric keys.
for i = 100, 355 do t[i] = "dense " .. i end
for i, key in ipairs(keys) do assert(t[key] == "key " .. i) end
local count = 0
for key, value in pairs(t) do
  assert(t[key] == value)
  count = count + 1
end
assert(count == #keys + 256)

for i, key in ipairs(keys) do t[key] = "updated " .. i end
for i, key in ipairs(keys) do assert(t[key] == "updated " .. i) end
t[0] = "zero"
assert(t[-0.0] == "zero")

local nan = 0/0
assert(t[nan] == nil)
assert(not pcall(function() t[nan] = "invalid" end))
for _, key in ipairs(keys) do t[key] = nil; assert(t[key] == nil) end
count = 0
for key, value in pairs(t) do
  assert(key >= 100 and key <= 355 and value == "dense " .. key)
  count = count + 1
end
assert(count == 256)
