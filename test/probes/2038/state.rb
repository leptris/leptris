require "psych"
require "yeptris"

collect = lambda do |obj, out|
  case obj
  when Hash
    obj.each { |k, v| out << k.to_s; collect.call(v, out) }
  when Array
    obj.each { |v| collect.call(v, out) }
  end
end

oracle_keys = []
collect.call(Psych.parse_file("diagnostics.yml").to_ruby, oracle_keys)

check = lambda do |label, oracle_keys|
  yep_keys = []
  collect.call(Yeptris::Psych.parse_file("diagnostics.yml").to_ruby, yep_keys)
  only_o = oracle_keys - yep_keys
  only_y = yep_keys - oracle_keys
  if only_o.empty? && only_y.empty?
    puts "#{label}: CLEAN"
  else
    puts "#{label}: MANGLED (#{only_o.length} oracle-only, #{only_y.length} yep-only)"
    puts "  e.g. only-yep: #{only_y.first(5).inspect}"
  end
end

check.call("pass1 first-parse", oracle_keys)
small = "---\nfoo: bar\nbaz: qux\nquux: 42\n"
10.times { Yeptris::Psych.parse(small) }
check.call("after 10x small parses", oracle_keys)
mid = File.read("diagnostics.yml").lines.first(900).join
2.times { Yeptris::Psych.parse(mid) rescue nil }
check.call("after 2x truncated-file parses", oracle_keys)
GC.start
check.call("after GC.start", oracle_keys)
