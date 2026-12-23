// The language of calc.peg: one expression per line
module.exports = grammar({
  name: 'calc',

  extras: $ => [/[ \t]/],

  rules: {
    source_file: $ => seq(repeat(seq(optional($.expression), '\n')), optional($.expression)),

    expression: $ => choice(
      prec.left(1, seq($.expression, choice('+', '-'), $.term)),
      $.term,
    ),

    term: $ => choice(
      prec.left(2, seq($.term, choice('*', '/'), $.factor)),
      $.factor,
    ),

    factor: $ => choice(
      $.number,
      seq('(', $.expression, ')'),
      seq(choice('+', '-'), $.factor),
    ),

    number: _ => /[0-9]+/,
  },
});
