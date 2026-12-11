require "yeptris"
data = File.read("/w/diagnostics.yml")
vals = ::FFI::MemoryPointer.new(:pointer)
cnt = ::FFI::MemoryPointer.new(:size_t)
arena_p = ::FFI::MemoryPointer.new(:pointer)
alen = ::FFI::MemoryPointer.new(:size_t)
rc = Yeptris::FFI.yeptris_value_drain(data, data.bytesize, 1, vals, cnt, arena_p, alen)
n = cnt.read_ulong
va = arena_p.read_pointer.read_bytes(alen.read_ulong)
vp = vals.read_pointer
puts "rc=#{rc} count=#{n} arena_len=#{alen.read_ulong} vp_null=#{vp.null?}"
3.times do |i|
  rec = vp.get_bytes(i * 24, 24)
  puts "rec#{i}: #{rec.unpack("C4NNN").inspect} raw=#{rec.unpack1("H*")[0, 48]}"
end
# find records whose slice equals a known early scalar "requirements" or contains 'format'
n.times do |i|
  rec = vp.get_bytes(i * 24, 24)
  kind, tag, is_key, b, off, len, p = rec.unpack("C4NNN")
  next if len.zero? || len > 40 || off >= alen.read_ulong
  s = va[off, len]
  next unless s == "format" || s == "requirements"
  puts "found #{s.inspect}: i=#{i} kind=#{kind} key=#{is_key} off=#{off} len=#{len}"
end
