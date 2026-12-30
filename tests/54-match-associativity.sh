# This parses as (word ~ "b") ~ "a"
printf 'ab bc ca\n' | bp '{word ~ "b" ~ "a"}' -r '<@0>'
printf 'ab bc ca\n' | bp '{word ~ "b" !~ "a"}' -r '<@0>'
