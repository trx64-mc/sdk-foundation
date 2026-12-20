# core: vc20+ovtest
Feature: The screen service (T335): a library takes the whole picture while the machine is frozen and gives it back; the base is black; the freeze hook runs on every path (the test library of tests/ui/ovtest)

  Scenario: S7 - the hook runs at every start of a freeze and menu_closed at every close
    Given the menu is closed
    When I note what the core's hooks counted
    And the menu is open
    Then since then the hook freeze_start ran 1 time and menu_closed 0 times
    When I press RUN/STOP
    Then since then the hook freeze_start ran 1 time and menu_closed 1 time

  Scenario: S1 - the library takes the picture while the machine is frozen: the menu goes, its buffer shows at the place and size it set, and the menu is as before when it gives the picture back
    Given the menu is open
    When I save the picture "t335-s1-menu"
    And the test library takes the picture
    And the test library shows its picture
    And I save the picture "t335-s1-during"
    Then the picture "t335-s1-during" shows the library's picture A in the middle and black around it
    And the picture "t335-s1-during" has no white pixel
    And the test library holds the picture
    And the menu is shown
    When the test library gives the picture back
    And I save the picture "t335-s1-after"
    Then the test library does not hold the picture
    And the picture "t335-s1-after" shows no picture of the library
    And the picture "t335-s1-after" is the picture "t335-s1-menu"
    And the test library was told 0 times that the base took the picture back

  Scenario: S2 - the library flips several times: no shown frame has a white pixel or a half drawn picture
    Given the test library takes the picture
    And the test library shows its picture
    When I save the picture "t335-s2-0"
    Then the picture "t335-s2-0" shows the library's picture A in the middle and black around it
    And the picture "t335-s2-0" has no white pixel
    When the test library flips its picture
    And I save the picture "t335-s2-1"
    Then the picture "t335-s2-1" shows the library's picture B in the middle and black around it
    And the picture "t335-s2-1" has no white pixel
    When the test library flips its picture
    And I save the picture "t335-s2-2"
    Then the picture "t335-s2-2" shows the library's picture A in the middle and black around it
    And the picture "t335-s2-2" has no white pixel
    When the test library flips its picture
    And I save the picture "t335-s2-3"
    Then the picture "t335-s2-3" shows the library's picture B in the middle and black around it
    And the picture "t335-s2-3" has no white pixel
    When the test library flips its picture
    And I save the picture "t335-s2-4"
    Then the picture "t335-s2-4" shows the library's picture A in the middle and black around it
    And the picture "t335-s2-4" has no white pixel

  Scenario: S3 - the menu key while the library holds the picture: the picture is the base's again and the library is told
    Given the test library holds the picture
    When I press the menu button
    And I save the picture "t335-s3-after"
    Then the test library does not hold the picture
    And the test library was told 1 time that the base took the picture back
    And the picture "t335-s3-after" shows no picture of the library
    And the menu is shown
    When I press RUN/STOP
    Then the menu is closed

  Scenario: S4 - an application takes the picture and returns without giving it back: the base has the picture again, the menu is as before
    Given the menu is open
    When I save the picture "t335-s4-menu"
    And the test application starts
    And I save the picture "t335-s4-during"
    Then the picture "t335-s4-during" shows the application's red picture in the middle and black around it
    And the picture "t335-s4-during" has no white pixel
    When the test application has ended
    And I save the picture "t335-s4-after"
    Then the picture "t335-s4-after" shows no picture of the application
    And the picture "t335-s4-after" is the picture "t335-s4-menu"
    And the menu is shown
    When I press RUN/STOP
    Then the menu is closed

  Scenario: S8 - a library starts a freeze: the machine stops, the hook runs, the menu shows
    Given the menu is closed
    When I note what the core's hooks counted
    And the test library starts a freeze
    Then the menu is shown
    And since then the hook freeze_start ran 1 time and menu_closed 0 times
    When I press RUN/STOP
    Then the menu is closed
    And since then the hook freeze_start ran 1 time and menu_closed 1 time

  Scenario: S8 - a library starts a freeze with the picture: no menu shows, the picture is the library's, the hook ran
    Given the menu is closed
    When I note what the core's hooks counted
    And the test library starts a freeze and takes the picture
    Then the test library holds the picture
    And since then the hook freeze_start ran 1 time and menu_closed 0 times
    When the test library shows its picture
    And I save the picture "t335-s8-during"
    Then the picture "t335-s8-during" shows the library's picture A in the middle and black around it
    When I press the menu button
    Then the test library does not hold the picture
    And the menu is shown
    When I press RUN/STOP
    Then the menu is closed
    And since then the hook freeze_start ran 1 time and menu_closed 1 time

  Scenario: S5 - the machine stands: the base is black beside the still, never white
    Given the test library takes its element away
    And the test library paints the machine's picture
    And the menu is closed
    When the test library pauses the machine
    And I save the picture "t335-s5-standing"
    Then the picture "t335-s5-standing" has black beside the still
    When the test library resumes the machine
