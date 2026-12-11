require "psych"
require "yeptris"

oracle_keys = []
yep_keys = []

collect = lambda do |obj, out|
  case obj
  when Hash
    obj.each { |k, v| out << k.to_s; collect.call(v, out) }
  when Array
    obj.each { |v| collect.call(v, out) }
  end
end

oracle = Psych.parse_file("diagnostics.yml")
collect.call(oracle.to_ruby, oracle_keys)

yep = Yeptris::Psych.parse_file("diagnostics.yml")
collect.call(yep.to_ruby, yep_keys)

puts "oracle keys: #{oracle_keys.length}, yeptris keys: #{yep_keys.length}"

only_oracle = oracle_keys - yep_keys
only_yep = yep_keys - oracle_keys
puts "keys only in oracle: #{only_oracle.inspect}" unless only_oracle.empty?
puts "keys only in yeptris: #{only_yep.inspect}" unless only_yep.empty?

if only_oracle.empty? && only_yep.empty?
  puts "KEYS CLEAN"
else
  puts "KEYS MANGLED"
end

expected = "png.mDCv.max-luminance-zero"
unless yep_keys.include?(expected)
  near = yep_keys.grep(/mDCv/)
  puts "expected #{expected.inspect} missing; mDCv family seen: #{near.inspect}"
end
