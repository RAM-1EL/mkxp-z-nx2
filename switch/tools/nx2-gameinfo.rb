#!/usr/bin/env ruby
# Fiche d'un jeu avant de le tester sur mkxp-z NX2.
#
#   switch/tools/nx2-gameinfo.rb <dossier du jeu | jeu.mkxpz | jeu.zip | jeu.rar | jeu.7z>
#
# Lit Game.ini, mkxp.json, les scripts (Scripts.rxdata, PluginScripts.rxdata,
# Data/Scripts/**/*.rb, et ceux d'une archive .rgssad) et la liste des
# fichiers, sans rien modifier, puis donne : RGSS (XP/VX/VX Ace), version de
# Pokémon Essentials, et ce qui risque de poser problème sur Switch (Win32API,
# souris, vidéos, MIDI, threads, réseau, polices Windows...). Un dossier sans
# Game.ini mais avec un seul .mkxpz/.zip est lu à travers cette archive. Dans
# une archive téléchargée, le jeu peut être dans un sous-dossier (celui qui a
# Game.ini). .rar et .7z passent par bsdtar (libarchive).
require "zlib"
require "json"
require "open3"
require "tmpdir"
require "fileutils"

class Source
  attr_reader :label, :files

  def self.open(path)
    if File.directory?(path) && !File.exist?(File.join(path, "Game.ini"))
      arcs = Dir.children(path).select { |f| f =~ /\.(mkxpz|zip)\z/i }
      return Zip.new(File.join(path, arcs[0])) if arcs.size == 1
    end
    return Dir_.new(path) if File.directory?(path)
    path =~ /\.(mkxpz|zip)\z/i ? Zip.new(path) : Tar.new(path)
  end

  # The game's folder inside a downloaded archive: the shortest path holding
  # Game.ini (or Game.exe). Files are then named from it.
  def strip_root!
    top = @all.select { |f| f =~ %r{(\A|/)game\.(ini|exe)\z}i }.min_by(&:size)
    @prefix = top ? top[0, top.rindex("/").to_i + (top.include?("/") ? 1 : 0)] : ""
    @files = @all.select { |f| f.start_with?(@prefix) }.map { |f| f[@prefix.size..] }
  end

  # Path whatever its case and slashes (Windows games), or nil.
  def find(name)
    want = name.tr("\\", "/").sub(%r{\A\./}, "").downcase
    @index ||= files.to_h { |f| [f.downcase, f] }
    @index[want]
  end
end

class Dir_ < Source
  def initialize(root)
    @root = root
    @label = root
    # One find call: a stat per file is slow on a Windows drive (/mnt/...).
    out, st = Open3.capture2("find", root, "-type", "f", "-printf", "%P\t%s\n")
    abort "find a échoué sur #{root}" unless st.success?
    @sizes = out.split("\n").to_h { |l| n, z = l.split("\t"); [n, z.to_i] }
    @files = @sizes.keys
    @prefix = ""
  end

  def read(f) = File.binread(File.join(@root, f))
  def size(f) = @sizes[f] || 0
end

class Zip < Source
  def initialize(arc)
    @arc = arc
    @label = arc
    out, st = Open3.capture2("unzip", "-Z1", arc)
    abort "unzip n'arrive pas à lire #{arc}" unless st.success?
    @all = out.split("\n").reject { |f| f.end_with?("/") }
    @sizes = {}
    Open3.capture2("unzip", "-Zl", arc)[0].each_line do |l|
      c = l.split(/\s+/, 10)
      @sizes[c[9].chomp] = c[3].to_i if c.size == 10
    end
    strip_root!
  end

  def read(f)
    out, st = Open3.capture2("unzip", "-p", @arc, (@prefix + f).gsub(/([\[\]*?])/, '\\\\\1'), binmode: true)
    st.success? ? out : ""
  end

  def size(f) = @sizes[@prefix + f] || 0
end

# .rar, .7z and other archives, through bsdtar (read only).
class Tar < Source
  def initialize(arc)
    @arc = arc
    @label = arc
    out, st = Open3.capture2("bsdtar", "-tvf", arc)
    abort "bsdtar n'arrive pas à lire #{arc}" unless st.success?
    @sizes = {}
    out.each_line do |l|
      next if l.start_with?("d")
      c = l.chomp.split(/\s+/, 9)
      @sizes[c[8]] = c[4].to_i if c.size == 9
    end
    @all = @sizes.keys
    strip_root!
  end

  # The files this tool reads (Data/, Plugins/, .ini, .json, .rgssad) come
  # out in one pass into a temporary folder: bsdtar reads the whole archive
  # for each extraction (a .rar with 300 scripts took minutes).
  def read(f)
    unless @tmp
      @tmp = Dir.mktmpdir("nx2-gameinfo")
      at_exit { FileUtils.rm_rf(@tmp) }
      pats = %w[Data/* Plugins/* *.ini *.json *.rgssad].map { |x| "--include=#{@prefix}#{x}" }
      Open3.capture2e("bsdtar", "-xf", @arc, "-C", @tmp, *pats)
    end
    local = File.join(@tmp, @prefix + f)
    return File.binread(local) if File.file?(local)
    out, st = Open3.capture2("bsdtar", "-xOf", @arc, @prefix + f, binmode: true)
    st.success? ? out : ""
  end

  def size(f) = @sizes[@prefix + f] || 0
end

# Every zlib-compressed string inside a Marshal dump (Scripts.rxdata:
# [id, name, code]; PluginScripts.rxdata: [name, meta, [[file, code]...]]).
def scripts_in(data)
  out = []
  walk = lambda do |o|
    case o
    when Array then o.each { |x| walk.(x) }
    when String
      if o.bytesize > 2 && o.getbyte(0) == 0x78
        out << (Zlib::Inflate.inflate(o) rescue nil)
      end
    end
  end
  walk.(Marshal.load(data))
  out.compact.map { |s| s.force_encoding("UTF-8").scrub }
rescue StandardError => e
  warn "  (scripts illisibles : #{e.class} #{e.message[0, 80]})"
  []
end

abort "usage : #{$0} <dossier | jeu.mkxpz | jeu.zip>" if ARGV.empty?
src = Source.open(ARGV[0])
files = src.files
puts "== #{src.label}"
puts "   #{files.size} fichiers, #{(files.sum { |f| src.size(f) } / 1048576.0).round} Mo"

# --- Game.ini, RGSS
# Game.ini, or another top-level .ini with a [Game] section (Uranium.ini,
# "Pocket Mirror.ini": named after the game's .exe, as the engine accepts).
ini_file = src.find("Game.ini") || files.find do |f|
  f !~ %r{/} && f =~ /\.ini\z/i && src.read(f).force_encoding("BINARY") =~ /^\[Game\]/i
end
ini = ini_file ? src.read(ini_file).force_encoding("BINARY") : ""
title = ini[/^Title=(.*)$/i, 1]&.strip&.force_encoding("UTF-8")&.scrub
lib = ini[/^Library=(.*)$/i, 1]&.strip
scripts_path = ini[/^Scripts=(.*)$/i, 1]&.strip
rgss = case lib.to_s
       when /RGSS1/i then 1
       when /RGSS2/i then 2
       when /RGSS3/i then 3
       end
rgss ||= if files.any? { |f| f =~ /\.rvdata2\z/i } then 3
         elsif files.any? { |f| f =~ /\.rvdata\z/i } then 2
         elsif files.any? { |f| f =~ /\.rxdata\z/i } then 1
         elsif files.any? { |f| f =~ /\.rgss3a\z/i } then 3
         elsif files.any? { |f| f =~ /\.rgss2a\z/i } then 2
         elsif files.any? { |f| f =~ /\.rgssad\z/i } then 1
         end
maker = { 1 => "RPG Maker XP (RGSS1)", 2 => "RPG Maker VX (RGSS2)", 3 => "RPG Maker VX Ace (RGSS3)" }[rgss] || "inconnu"
puts "   titre : #{title.inspect}, moteur : #{maker}, Library=#{lib.inspect}"
crypt = files.select { |f| f =~ /\.rgss(ad|2a|3a)\z/i }
puts "   archive chiffrée : #{crypt.join(', ')} (mkxp-z la lit)" unless crypt.empty?
if (j = src.find("mkxp.json"))
  cfg = (JSON.parse(src.read(j).gsub(%r{^\s*//.*$}, "").gsub(/,(\s*[}\]])/, '\\1')) rescue nil)
  keys = cfg ? cfg.slice("rgssVersion", "defScreenW", "defScreenH", "fixedFramerate", "midiSoundFont",
                         "preloadScript", "pathCache", "execName").compact : "illisible"
  puts "   mkxp.json : #{keys}"
end

# --- Scripts
code = []
sp = src.find(scripts_path.to_s) || src.find("Data/Scripts.rxdata") || src.find("Data/Scripts.rvdata") ||
     src.find("Data/Scripts.rvdata2")
code += scripts_in(src.read(sp)) if sp
# Scripts inside an encrypted archive (old games: Game.rgssad), read with
# nx2-rgssad.py into a temporary folder.
if !sp && (arc = crypt.first)
  Dir.mktmpdir("nx2-gameinfo") do |tmp|
    a = File.join(tmp, "game.rgss")
    File.binwrite(a, src.read(arc))
    Open3.capture2e("python3", "-I", File.join(__dir__, "nx2-rgssad.py"), a, tmp, "Scripts")
    s = Dir.glob(File.join(tmp, "**/Scripts.r{x,v}data{,2}"), File::FNM_CASEFOLD).first
    if s
      code += scripts_in(File.binread(s))
      puts "   scripts lus dans #{arc}"
    end
  end
end
if (pp = src.find("Data/PluginScripts.rxdata"))
  code += scripts_in(src.read(pp))
end
rb = files.select { |f| f =~ %r{\A(Data/Scripts|Plugins)/.*\.rb\z}i }
code += rb.map { |f| src.read(f).force_encoding("UTF-8").scrub }
all = code.join("\n")
plugins = files.map { |f| f[%r{\APlugins/([^/]+)/}i, 1] }.compact.uniq
puts "   scripts : #{code.size} (#{(all.bytesize / 1024.0).round} Ko)" + (plugins.empty? ? "" : ", plugins : #{plugins.join(', ')}")

# --- Pokémon Essentials
ver = all[/module\s+Essentials\b.*?VERSION\s*=\s*["']([\d.]+)/m, 1] ||
      all[/ESSENTIALS_?VERSION\s*=\s*["']v?([\d.]+)/, 1]
# Versions named in comments or credits (third-party scripts say which
# Essentials they were written for): a hint only.
hints = all.scan(/Essentials\s*(?:v|version\s*)(\d+(?:\.\d+)*)/i).flatten.tally.sort_by { |_, n| -n }.first(5)
essentials = all =~ /PokeBattle_|PokemonMapFactory|pbLoadRxData|GameData::Species|class\s+PokemonGlobalMetadata/
gen = if all =~ /class\s+Battle\b/ && all =~ /module\s+GameData/ then "v20 ou plus (Battle::, GameData)"
      elsif all =~ /module\s+GameData/ && ver && ver.to_f < 19 then "v18 (début de GameData, PokeBattle_)"
      elsif all =~ /module\s+GameData/ then "v19 (GameData, encore PokeBattle_)"
      elsif all =~ /PokeBattle_/ then "v18 ou plus ancien (PokeBattle_, PBSpecies)"
      end
if essentials
  puts "   Pokémon Essentials : #{ver ? "v#{ver}" : 'version non écrite'}#{gen ? " ; structure : #{gen}" : ''}"
  puts "   versions citées dans les commentaires (indice) : #{hints.map { |v, n| "v#{v} x#{n}" }.join(', ')}" unless hints.empty?
  # The version written in the scripts wins over the structure (v18.1
  # already had GameData but runs on RGSS's Ruby 1.8: Project Revival).
  ruby3 = ver ? ver.to_f >= 19 : gen.to_s.start_with?("v19", "v20")
  ruby = if ruby3 then "Ruby 3 (écrit pour mkxp-z)"
         else "Ruby 1.8 (écrit pour RGSS/Windows : nx_compat.rb s'en charge)"
         end
  puts "   Ruby attendu : #{ruby}"
else
  puts "   pas Pokémon Essentials (RPG Maker classique)"
end

# --- Risques sur Switch
risks = []
w32 = Hash.new(0)
all.scan(/Win32API\.new\(\s*["']([^"']+)["']\s*,\s*["']([^"']+)["']/) { |d, f| w32["#{d.downcase.sub(/\.dll\z/, '')}:#{f}"] += 1 }
risks << "Win32API (#{w32.size} fonctions, répondues 0) : #{w32.keys.first(12).join(', ')}#{w32.size > 12 ? '…' : ''}" unless w32.empty?
risks << "MiniFFI / DLL directes" if all =~ /MiniFFI|Fiddle|DL::Importer/
# DLLs beside Game.exe only (installers and updaters bring their own).
dlls = files.select { |f| f !~ %r{/} && f =~ /\.dll\z/i && f !~ /RGSS\d|msvc|vcruntime|libgcc|libstdc|zlib|SDL|openal|mkxp|ruby/i }
extra = files.map { |f| f[%r{\A(\.git|REQUIRED_BY_INSTALLER_UPDATER|[^/]*[Uu]pdater[^/]*)/}, 1] }.compact.uniq
unless extra.empty?
  mb = (files.select { |f| extra.any? { |e| f.start_with?(e + "/") } }.sum { |f| src.size(f) } / 1048576.0).round
  risks << "dossiers inutiles sur Switch (#{extra.join(', ')} : #{mb} Mo à ne pas copier)"
end
risks << "DLL fournies avec le jeu (fonctions natives absentes sur Switch) : #{dlls.first(8).join(', ')}" unless dlls.empty?
risks << "souris (pas de souris sur Switch)" if all =~ /GetCursorPos|ScreenToClient|\bMouse\b|Input\.mouse|mouse_x|Mouse_/
risks << "threads (Thread.new x#{all.scan(/Thread\.new/).size} : émulés par fibres)" if all.include?("Thread.new")
risks << "processus externes (system/spawn/popen)" if all =~ /\bsystem\s*\(|IO\.popen|\bspawn\s*\(|%x[\[{(]|`[^`\n]+`/
risks << "relance par F12 (system(\"Game\"), géré par nx2_restart)" if all =~ /system\(\s*["']Game/
risks << "réseau (Socket/HTTP : en ligne absent)" if all =~ /TCPSocket|Socket\.new|HTTPLite|pbDownloadToString|WinHttp|Net::HTTP/i
risks << "Graphics.play_movie" if all.include?("play_movie")
risks << "mciSendString (vidéo/son via Windows MCI)" if all.include?("mciSendString")
res = all.scan(/resize_screen\(\s*(\d+)\s*,\s*(\d+)/).uniq.map { |w, h| "#{w}x#{h}" }
risks << "résolutions demandées : #{res.join(', ')}" unless res.empty?
risks << "plein écran Windows (Alt+Entrée simulé, keybd_event)" if all =~ /keybd_event/
puts "\n== Risques sur Switch"
puts(risks.empty? ? "   rien de particulier" : risks.map { |r| "   - #{r}" })

# --- Médias
ext = ->(re) { files.grep(re).group_by { |f| File.extname(f).downcase }.transform_values(&:size) }
audio = ext.(%r{\AAudio/}i)
movies = ext.(%r{(\A|/)Movies?/}i)
puts "\n== Médias"
puts "   audio : #{audio.map { |e, n| "#{e} #{n}" }.join(', ')}"
bad_audio = audio.keys & %w[.wma .m4a .aac .flac .mod .xm .it .s3m]
puts "   formats audio à vérifier : #{bad_audio.join(', ')}" unless bad_audio.empty?
puts "   MIDI : #{audio.slice('.mid', '.midi').values.sum} fichiers (soundfont : sdmc:/mkxp/soundfonts/ ou celle du jeu : " +
     "#{files.grep(/\.sf[23]\z/i).first(3).join(', ').then { |s| s.empty? ? 'aucune' : s }})" if (audio.keys & %w[.mid .midi]).any?
unless movies.empty?
  bad = movies.keys - [".ogv"]
  puts "   vidéos : #{movies.map { |e, n| "#{e} #{n}" }.join(', ')}#{bad.empty? ? '' : ' (seul .ogv Theora est lu par mkxp-z)'}"
end
fonts = files.grep(%r{\AFonts/}i).map { |f| File.basename(f) }
wanted = all.scan(/(?:FONT_?NAME|font\.name|default_name|Font\.new)\s*\(?\s*=?\s*\[?\s*["']([^"']{3,40})["']/i).flatten.uniq
puts "   polices du jeu : #{fonts.empty? ? 'aucune' : fonts.first(10).join(', ') + (fonts.size > 10 ? '…' : '')}"
puts "   polices nommées dans les scripts : #{wanted.first(12).join(', ')}" unless wanted.empty?
