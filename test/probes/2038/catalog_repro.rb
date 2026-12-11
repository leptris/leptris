require "png_conform"
begin
  require "leptris"
  puts "leptris #{Gem.loaded_specs["leptris"]&.version} loaded"
rescue LoadError
  puts "no leptris"
end

path = ARGV[0] || "diagnostics.yml"
cat = PngConform::Diagnostics::Catalog.load(path)
ids = cat.requirements.map(&:id)
expected = "png.mDCv.max-luminance-zero"
puts "requirements: #{ids.length}"
mdcv = ids.select { |i| i.include?("mDCv") }
puts "mDCv ids: #{mdcv.inspect}"
if ids.include?(expected)
  puts "CATALOG CLEAN"
else
  puts "CATALOG MANGLED"
  puts "mDCv family: #{mdcv.inspect}"
end
