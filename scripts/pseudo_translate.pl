#!/usr/bin/env perl
# Writes a pseudo-locale .ts file for finding untranslated strings and truncated layouts
# (L6.1 in docs/localization-spec.md).
#
# Every source string becomes "[Ŝàṁƥļé ţéẋţ ~~~]": letters get accents, the text is padded by
# about 30% and bracketed, so a bare English string, a clipped end or a missing "]" shows at a
# glance. Placeholders (%1, %L1, %n, %Ln), HTML tags, entities and line breaks are kept, and
# Qt date formats ("MMMM yyyy") and shortcut texts stay as they are. Plural messages take their
# English forms from the plurals-only zinc_en.ts.
#
# Usage: pseudo_translate.pl --sources zinc_ja.ts --plurals zinc_en.ts --language en_XA --output OUT.ts
use strict;
use warnings;
use utf8;
use Getopt::Long;

binmode(STDOUT, ':encoding(UTF-8)');
binmode(STDERR, ':encoding(UTF-8)');

my ($sources, $plurals, $language, $output) = ('', '', 'en_XA', '');
GetOptions(
    'sources=s'  => \$sources,
    'plurals=s'  => \$plurals,
    'language=s' => \$language,
    'output=s'   => \$output,
) or die "bad arguments\n";
die "missing --sources or --output\n" unless $sources && $output;

my %accent = (
    a => 'à', b => 'ƀ', c => 'ç', d => 'ď', e => 'é', f => 'ƒ', g => 'ĝ', h => 'ĥ', i => 'î',
    j => 'ĵ', k => 'ķ', l => 'ļ', m => 'ṁ', n => 'ñ', o => 'ö', p => 'ƥ', q => 'ʠ', r => 'ŕ',
    s => 'š', t => 'ţ', u => 'ü', v => 'ṽ', w => 'ŵ', x => 'ẋ', y => 'ý', z => 'ž',
    A => 'À', B => 'Ɓ', C => 'Ç', D => 'Ď', E => 'É', F => 'Ƒ', G => 'Ĝ', H => 'Ĥ', I => 'Î',
    J => 'Ĵ', K => 'Ķ', L => 'Ļ', M => 'Ṁ', N => 'Ñ', O => 'Ö', P => 'Ƥ', Q => 'Ǫ', R => 'Ŕ',
    S => 'Š', T => 'Ţ', U => 'Ü', V => 'Ṽ', W => 'Ŵ', X => 'Ẋ', Y => 'Ý', Z => 'Ž',
);

sub read_file {
    my ($path) = @_;
    open(my $fh, '<:encoding(UTF-8)', $path) or die "cannot read $path: $!\n";
    local $/;
    return <$fh>;
}

sub xml_unescape {
    my ($text) = @_;
    $text =~ s/&lt;/</g;
    $text =~ s/&gt;/>/g;
    $text =~ s/&quot;/"/g;
    $text =~ s/&apos;/'/g;
    $text =~ s/&#x([0-9a-fA-F]+);/chr(hex($1))/ge;
    $text =~ s/&#([0-9]+);/chr($1)/ge;
    $text =~ s/&amp;/&/g;
    return $text;
}

sub xml_escape {
    my ($text) = @_;
    $text =~ s/&/&amp;/g;
    $text =~ s/</&lt;/g;
    $text =~ s/>/&gt;/g;
    $text =~ s/"/&quot;/g;
    $text =~ s/'/&apos;/g;
    return $text;
}

# Texts that are data for Qt rather than words: date formats and key sequences.
sub keep_verbatim {
    my ($text) = @_;
    return 1 if $text =~ /^[dMyhHmszapAPt\s.:\/,'-]+$/ && $text =~ /([dMyhHms])\1/;
    return 1 if $text =~ /^(?:(?:Ctrl|Shift|Alt|Meta|Cmd)\+)+\S+$/;
    return 1 if $text !~ /[A-Za-z]/;
    return 0;
}

# The pseudo text for one source string (unescaped in, unescaped out).
sub pseudo {
    my ($text) = @_;
    return $text if keep_verbatim($text);
    my $result = '';
    my $letters = 0;
    # Placeholders, tags and entities pass through; everything else gets accents.
    for my $part (split /(%L?\d+|%L?n|<[^>]*>|&[#\w]+;)/, $text) {
        next unless length $part;
        if ($part =~ /^(?:%L?\d+|%L?n|<[^>]*>|&[#\w]+;)$/) {
            $result .= $part;
            next;
        }
        $letters += () = $part =~ /[A-Za-z]/g;
        $part =~ s/([A-Za-z])/$accent{$1}/g;
        $result .= $part;
    }
    my $padding = '~' x int(($letters * 3 + 9) / 10);
    # Keep a trailing line break or space outside the brackets.
    my ($body, $tail) = $result =~ /^(.*?)(\s*)$/s;
    return "[$body" . ($padding ne '' ? " $padding" : '') . "]$tail";
}

# English plural forms by context and source, from the plurals-only .ts.
my %plural_forms;
if ($plurals) {
    my $text = read_file($plurals);
    while ($text =~ m{<context>\s*<name>(.*?)</name>(.*?)</context>}gs) {
        my ($context, $body) = ($1, $2);
        while ($body =~ m{<message numerus="yes">\s*<source>(.*?)</source>(.*?)</message>}gs) {
            my ($source, $rest) = ($1, $2);
            my @forms = $rest =~ m{<numerusform>(.*?)</numerusform>}gs;
            $plural_forms{"$context\x00$source"} = [map { xml_unescape($_) } @forms] if @forms;
        }
    }
}

my $input = read_file($sources);
my $count = 0;
my $out = '';
while ($input =~ m{(<context>\s*<name>(.*?)</name>.*?</context>)}gs) {
    my ($block, $context) = ($1, $2);
    $block =~ s{(<message(\s+numerus="yes")?>\s*<source>(.*?)</source>(.*?))<translation[^>]*>.*?</translation>}{
        my ($head, $numerus, $source) = ($1, $2, xml_unescape($3));
        $count++;
        if ($numerus) {
            my $forms = $plural_forms{"$context\x00" . xml_escape($source)} // [$source, $source];
            my $inner = join('', map { "\n            <numerusform>" . xml_escape(pseudo($_)) . '</numerusform>' } @$forms);
            "$head<translation>$inner\n        </translation>";
        } else {
            "$head<translation>" . xml_escape(pseudo($source)) . '</translation>';
        }
    }gse;
    $out .= "$block\n";
}

open(my $fh, '>:encoding(UTF-8)', $output) or die "cannot write $output: $!\n";
print $fh qq{<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n};
print $fh qq{<TS version="2.1" language="$language" sourcelanguage="en">\n};
print $fh $out;
print $fh "</TS>\n";
close($fh);
print "pseudo_translate: $count message(s) written to $output\n";
