require "yeptris"
path = ARGV[0]
exp = "png.mDCv.max-luminance-zero"

def keys_of_file(path)
  h = Yeptris::Psych.safe_load_file(path)
  out = []
  walk = lambda { |o| o.each { |k, v| out << k.to_s; walk.call(v) if v.is_a?(Hash) } if o.is_a?(Hash) }
  walk.call(h)
  out
end

def keys_of_ast(node, out)
  case node
  when ->(n) { n.respond_to?(:children) && n.children }
    node.children.each { |c| keys_of_ast(c, out) }
  when ->(n) { n.respond_to?(:value) }
    out << node.value.to_s if node.is_a?(Yeptris::Psych::Nodes::Scalar)
  end
end

puts "== 1: safe_load_file ALONE (fresh)"
k = keys_of_file(path)
puts "   mangled: #{(k - [exp]).select { |x| x.include?("mDCv") }.inspect} (#{k.length} keys)"

puts "== 2: parse_file first, then safe_load_file"
ast = Yeptris::Psych.parse_file(path)
ak = []
keys_of_ast(ast, ak)
k = keys_of_file(path)
puts "   ast keys: #{ak.length}"
bad = k.select { |x| x.include?("mDCv") && x != exp }
puts "   second-parse mangled: #{bad.inspect} (#{k.length} keys)"

puts "== 3: safe_load_file twice"
k1 = keys_of_file(path)
k2 = keys_of_file(path)
bad2 = k2.select { |x| x.include?("mDCv") && x != exp }
puts "   second mangled: #{bad2.inspect}"

puts "== 4: full mDCv key census on parse 2 (any prefix diff)"
expected_mdcv = %w[
  png.mDCv.before-idat png.mDCv.before-plte png.mDCv.coordinate-range
  png.mDCv.max-luminance-high png.mDCv.max-luminance-zero png.mDCv.primary-sum
]
seen = k2.select { |x| x.include?("mDCv") }
puts "   expected present: #{expected_mdcv.select { |e| seen.include?(e) }.inspect}"
puts "   unexpected: #{(seen - expected_mdcv).inspect}"
puts "   missing: #{(expected_mdcv - seen).inspect}"
