# core: vc20+ovtest
Feature: The menu names the version of a ROM whose checksum the core's description lists (T378 S4); a file nobody lists is taken as before (S2) (the ROM role of tests/ui/ovtest/ovtest.toml)

  Scenario: S4 - the row of the role names the version of the file in the machine
    Given the menu is open on F5
    When I move to "KERNAL"
    And I save the picture "t378-s4-row"
    Then the item "KERNAL" shows "Auto (TEST-07 PAL)"

  Scenario: S4 - the list of the files that fit names the version of each known dump, S2 - a file nobody lists stands there with its size
    When I press RETURN
    And I save the picture "t378-s4-list"
    Then the item "kernal.bin" shows "TEST-07 PAL  8K"
    And the item "from the old machine.bin" shows "TEST-06 NTSC  8K"
    And the item "patched.bin" shows "8K"
    When I press RUN/STOP
    Then the menu is shown
