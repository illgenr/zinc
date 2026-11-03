This page lists the variables you can use in templates. It is built into Zinc and can't be edited. To use it as a starting point, right-click it and choose **Create Template from Page**.

# Using templates

Every page in the **Templates** notebook is a template. To make a new page from one:

- Right-click a page in the sidebar and choose **Create a Subpage from Template**
- Or type **/** in a page and choose **Page from Template**

**Create Template from Page** copies any page into this notebook, with its variables left as written.

# Variables

When a page is made from a template, every variable in its title and content is replaced. Variables in the journal path setting are replaced the same way.

## Date and time

| Variable | Result | Example |
| :-- | :-- | :-- |
| `%date` | Today's date | 2026-11-03 |
| `%yesterday` | Yesterday's date | 2026-11-02 |
| `%tomorrow` | Tomorrow's date | 2026-11-04 |
| `%datetime` | Date and time | 2026-11-03 14:05 |
| `%time` | Time, 24-hour | 14:05 |
| `%yyyy` | Year | 2026 |
| `%yy` | Two-digit year | 26 |
| `%mmmm` | Month name | November |
| `%mmm` | Short month name | Nov |
| `%mm` | Month number | 11 |
| `%dddd` | Weekday name | Tuesday |
| `%ddd` | Short weekday name | Tue |
| `%dd` | Day of the month | 03 |
| `%hh` | Hour, 24-hour | 14 |
| `%mi` | Minute | 05 |
| `%ss` | Second | 09 |

## Weeks

| Variable | Result | Example |
| :-- | :-- | :-- |
| `%w` | ISO week number | 45 |
| `%ww` | ISO week number, two digits | 45 |
| `%wyear` | The year the ISO week belongs to | 2026 |

ISO weeks start on Monday, and week 1 contains the year's first Thursday. Around New Year, the week's year can differ from the calendar year: 2025-12-30 is in week 1 of 2026. Pair week numbers with `%wyear`, not `%yyyy`: **%wyear Week %w**.

## Page

| Variable | Result |
| :-- | :-- |
| `%title` | The new page's title (in content only) |
| `%parent` | The title of the page it was created under |
| `%notebook` | The name of its notebook |
| `%user` | Your user name |

## Writing a percent sign

| Variable | Result |
| :-- | :-- |
| `%%` | A literal % |

Text after % that isn't a variable is left as it is, so 100% stays 100%. Use `%%` when the % comes right before letters that would read as a variable.

# Examples

| Template title | New page |
| :-- | :-- |
| %wyear Week %w | 2026 Week 45 |
| %date | 2026-11-03 |
| %dddd Standup | Tuesday Standup |
| %parent Notes | Projects Notes |

Month and weekday names follow the language setting. Dates from `%date`, `%datetime`, `%yesterday` and `%tomorrow` are always written year-month-day.
