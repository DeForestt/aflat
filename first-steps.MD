# First Steps with AFlat

## Installation

***Remember: If you have already installed AFlat, update the repository on your system.***<br>
Please see the [installation instructions](README.md) for the steps to download and build. If AFlat is already installed, you can move on to the next section. **This tutorial tracks the latest version of AFlat.**

To update AFlat, run the following command:

```bash
aflat update
```

You should see the update output.

### Development Best Practices

When building the compiler from source, use CMake:

```bash
cmake -S . -B build
cmake --build build -j2
```
From the repository root, rebuild all libraries with `bash ./rebuild-libs.sh`
after compiler or standard library changes. Run `./bin/a.test` for compiler
tests. In your AFlat project, `aflat run` runs the application and `aflat test`
runs its configured tests.

## First Project

To create the tutorial project, run the following command in your project directory:

```bash
aflat make tutorial
```
Use `--lib` before `make` if you want a library project instead of an executable.

The tutorial project will be created in the `tutorial` directory.  It includes
an `aflat.cfg` file that tells the build system what to compile and link.  The
project also contains a `src/main.af` entry point and a `src/test/test.af` file
used by the `aflat test` command.

### Adding dependencies

List additional modules under `[dependencies]` in `aflat.cfg`. For external
repositories, run:

```bash
aflat install <git_repo>
```

This clones the repository and updates the configuration automatically.

Open the `main.af` file in your favorite text editor. The file will look something like this:

```js
.needs <std>
import uni_string from "uni_string";
import {print} from "uni_string" under uni;

fn main() -> int {
    uni.print(`Hello, world!\n`);
    return 0;
};
```

Let's walk through the program line by line.

- The first line is the `.needs` directive. This tells AFlat that it needs the standard library, a collection of useful functions included in the AFlat distribution. The standard library is included in the `aflat/libraries/std/head` directory.
- The second line is the `import uni_string from "uni_string";` command. This tells AFlat to import the `uni_string` class from the `uni_string` library in the `aflat/libraries/std/src` directory. This library contains AFlat's modern string object, `uni_string`, along with associated string utilities.
- The third line is similar to the second, but this time it imports the `print` function from the `uni_string` library. The `under` command tells AFlat that the imported functions will use the specified `uni` namespace. This makes the function available as `uni.print` and helps avoid namespace pollution.
- The fifth line defines the main function. This is the function that is called when the program is run.
- The sixth line calls the `uni.print` function. This function prints the string `Hello, world!` to standard output.
- The seventh line returns 0. This is the value returned to the operating system when the program finishes.

Now type `aflat run` in the terminal to run the program. The program will print `Hello, world!` to standard output.

## Making it your own
Now we will make a few edits to the project. First, it would be nice for the world to know who the "Hello" is from. We do this by adding a new call to the `uni.print` function. Give it a try, and then look at our implementation below. Remember that `\n` represents a newline.

```js
.needs <std>
import uni_string from "uni_string";
import {print} from "uni_string" under uni;

fn main() -> int {
    uni.print("Hello, world!\n");
    uni.print("From the AFlat Team\n");
    return 0;
};
```

## Working with strings
When you show your program to your friends, it will be nice to have the program print out their name. Take a look at the code below.

```js
.needs <std>
import uni_string from "uni_string";
import {print, read_string} from "uni_string" under uni;

fn main() -> int {
	let name = uni.read_string("What is your name? ");
	uni.print(`Hello, {name}.\nFrom the AFlat Team.\n`);
	return 0;
};
```

Let's take a look at the new lines.
- The first new line is the `import uni_string from "uni_string";` command. This tells AFlat to import the `uni_string` data type from the `uni_string` library.
- The second new line is the `import {print, read_string} from "uni_string" under uni;` command. This tells AFlat to import the `print` and `read_string` functions from the `uni_string` library under the `uni` namespace. Calls to these functions must start with `uni.`, as in `uni.print` and `uni.read_string`. Importing functions by name makes the dependencies of this example explicit.
- The third new line is the `let name = uni.read_string("What is your name? ");` command. This tells AFlat to create a variable named `name` and assign it the value returned by `uni.read_string`. The `let` keyword allows AFlat to infer the variable's type. The function accepts an optional `uni_string` prompt and returns a `uni_string`.
- The last new line is the ``uni.print(`Hello, {name}.\nFrom the AFlat Team.\n`);`` command. This tells AFlat to call the `uni.print` function. The function takes a `uni_string` argument and prints it to standard output. The `{name}` is a placeholder for the value of the `name` variable, and `\n` is a newline character.
- Run the program with `aflat run` and see what happens.

## If/else statements
I take it back. We don't want other people to see our program—in fact, we want to make sure that the program runs only if the user enters the correct name. We can do this by adding an if/else statement.

```js
.needs <std>
import uni_string from "uni_string";
import {print, read_string} from "uni_string" under uni;

fn main() -> int {
	let name = uni.read_string("What is your name? ");
	if name == "Name" {
		uni.print(`Hello, {name}. \nFrom the AFlat Team.\n`);
	} else {
		uni.print("I don't know you... \nGo away!\n");
	};

	return 0;
};
```

The if statement checks whether the two `uni_string` values are equal. If they are equal, the if branch is executed. If they are not equal, the else branch is executed. Keep in mind that the else branch is optional. Also, if a branch contains only one statement, the curly braces are optional.


## Guessing Game
Now we will make a simple guessing game. The program will ask the user to guess a number. If the user guesses the number, the program will tell them they won. If the guess is wrong, the program will say whether it was too high or too low. Explanations are included in the comments.

```js
.needs <std>

import uni_string from "uni_string";
import {read_string, print} from "uni_string" under uni;

fn main() -> int {

    // Declare a variable that will hold the secret number.
    // We explicitly use `int` instead of `let` because numeric literals
    // can represent several numeric types (int, long, short, etc.).
    // Being explicit makes our intent clear and avoids ambiguity.
    int secret = 42;

    // Ask the user for input.
    //
    // read_string() displays the prompt and waits until the user presses Enter.
    // Whatever the user types is returned as a string.
    let guess = uni.read_string("Enter your guess: ");

    // The user's input is text, but we need a number before we can compare it.
    //
    // to_int() attempts to convert the string into an integer.
    // Because the conversion can fail (for example, if the user types "hello"),
    // it returns a `result<int>` rather than an int directly.
    //
    // We use `match` to handle both possible outcomes.
    let guessInt = match guess.to_int() {

        // The conversion succeeded.
        // Extract the integer from the Ok value and use it.
        Ok(i) => i,

        // The conversion failed.
        // Stop the program immediately with an error message.
        Err(err) => panic("Error converting string to int")
    };

    // Both `guessInt` and `secret` are now integers,
    // so we can compare them with comparison operators.

    // `==` checks if the two values are equal.
    if guessInt == secret
        uni.print("You guessed it!\n")

    // `<` checks if the left side is smaller than the right side.
    else if guessInt < secret
        uni.print("Too low!\n")

    // If neither of the previous conditions matched,
    // the guess must be larger than the secret number.
    else
        uni.print("Too high!\n");

    // Curly braces are optional when an if/else body contains
    // only a single statement. If you need multiple statements,
    // surround them with braces to create a block.

    // Returning 0 tells the operating system that the program
    // completed successfully.
    return 0;
};
```

## Loops
This game is a bit too hard. We cannot expect to guess the number in just one try. We need to keep track of how many guesses the user has made. We can do this by using a loop.

```js
.needs <std>

import uni_string from "uni_string";
import {read_string, print} from "uni_string" under uni;

fn main() -> int {
    // As before, we'll store the secret number in an integer.
    int secret = 42;

    // A `for` loop repeats a block of code.
    //
    // It has three parts:
    //   1. Initialization   -> runs once before the loop starts.
    //   2. Condition        -> checked before every iteration.
    //   3. Iterator         -> runs after each iteration.
    //
    // This loop gives the player up to 10 guesses.
    for mutable int i = 0; i < 10; i = i + 1 {

        // `i` changes every time through the loop, so it must be marked
        // `mutable`. After each guess, `i = i + 1` increments the counter.
        let guess = uni.read_string("Enter your guess: ");

        // Convert the user's input into an integer.
        // (See the previous tutorial for a detailed explanation of `match`.)
        let guessInt = match guess.to_int() {
            Ok(value) => value,
            Err(err) => panic("Error converting string to int")
        };

        if guessInt == secret {
            uni.print("You guessed it!\n");

            // `break` immediately exits the nearest loop.
            // Without it, the player would continue guessing even
            // after finding the correct answer.
            break;
        } else if guessInt < secret {
            uni.print("Too low!\n");
        } else {
            uni.print("Too high!\n");
        }
    };

    // Backticks create an interpolated string.
    // Anything inside `{}` is evaluated and inserted into the text.
    uni.print(`The secret number was {secret}\n`);

    return 0;
};
```

The `for` loop looks like this:

```js
for mutable int i = 0; i < 10; i = i + 1 {
	// do something
};
```

The first section creates a variable named `i` and sets it to 0. The second section is the condition, which is checked before each iteration to determine whether the loop should continue. The third section is the increment, which runs after each iteration to increase `i`. The loop continues until the condition is false.

## Random numbers
This game gets boring quickly. We need to make sure that the program doesn't always use the same number. We can do this by using a random number generator.

```js
.needs <std>

import uni_string from "uni_string";
import {read_string, print} from "uni_string" under uni;

// Import the Random class from the math module.
import Random from "math";

fn main() -> int {

    // Create a Random object and ask it for a random integer
    // between 0 (inclusive) and 100 (exclusive).
    //
    // Random() constructs a new Random object.
    // The '.' operator calls one of the object's methods.
    // The number inside the parentheses is an argument passed
    // to the method.
    int secret = Random().nextInt(100);

    for mutable int i = 0; i < 10; i = i + 1 {
        let guess = uni.read_string("Enter your guess: ");

        let guessInt = match guess.to_int() {
            Ok(value) => value,
            Err(err) => panic("Error converting string to int")
        };

        if guessInt == secret {
            uni.print("You guessed it!\n");
            break;
        } else if guessInt < secret {
            uni.print("Too low!\n");
        } else {
            uni.print("Too high!\n");
        }
    };

    // Since the number is now random, reveal it after the game ends
    // so the player knows what the correct answer was.
    uni.print(`The secret number was {secret}\n`);

    return 0;
};
```

Now we have imported the `Random` class from the math library. Its `nextInt(int n)` function returns a random number from 0, inclusive, to `n`, exclusive.


# Classes

A **class** is a blueprint for creating objects. It describes what data an object stores and what functions (called **methods**) belong to it.

Classes are declared with the `class` keyword followed by a name and a block.
They use unique ownership by default. `Student(...)` constructs on the stack;
`new Student(...)` constructs on the heap. Both participate in cleanup.

```js
class <ClassName> {
    // fields and methods go here
};
```

A class can contain two kinds of members:

* **Fields** - Variables that store the object's data.
* **Methods** - Functions that belong to the class and operate on that data.

Let's create a simple `Student` class.

```js
class Student {

    // Fields that belong to every Student object.
    // Fields that can be modified after the object is created
    // must be marked as `mutable`.

    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    fn init() -> Self { return my; };
};
```

Now let's create a `Student` object and use it.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    fn init() -> Self { return my; };
};

fn main() -> int {

    // Create a new Student object.
    // Since AFlat can infer the type, we can use `let`.
    let s = Student();

    // Access fields using the '.' operator.
    s.id = 1;
    s.name = "John";
    s.average = 90;

    // Read the fields back and print them.
    uni.print(`Student: {s.name} id: {s.id} average: {s.average}\n`);

    return 0;
};
```

The output should look similar to this:

```text
Student: John id: 1 average: 90
```

Notice that each field is accessed with the **`.` operator**. The same operator is also used to call methods, which we'll learn about next.

## Struct Literals

AFlat also allows objects to be created using a **struct literal**.

Instead of assigning each field individually, you provide the values in the same order that the fields are declared in the class.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

class Student {
    // This example intentionally contains only primitive fields.
    // Struct literals should not be used with resource-owning types
    // such as `uni_string`, vectors, maps, or other classes that
    // manage memory.

    mutable u64 id;
    mutable u64 average;
};

fn main() -> int {

    // Values are assigned by their position in the class.
    // The first value initializes `id`.
    // The second value initializes `average`.
    Student s = {
        1,
        90
    };

    uni.print(`Student: id: {s.id} average: {s.average}\n`);

    return 0;
};
```

The output should look similar to this:

```text
Student: id: 1 average: 90
```

> **⚠️ Warning**
>
> Struct literals are an advanced feature and should be used sparingly.
>
> Values are assigned **by the order the fields are declared**, not by their names. If you later reorder the fields in the class, every struct literal for that class must also be updated or it will initialize the wrong fields.
>
> More importantly, **struct literals bypass constructors and the ownership system**. Because of this, they cannot safely initialize owning types such as `uni_string`, vectors, maps, or other classes that manage resources. Using them with these types can break ownership semantics and lead to undefined behavior.
>
> Struct literals are intended primarily for simple **Plain Old Data (POD)** classes containing only primitive fields, or for specialized low-level code where you fully understand the tradeoffs.
>
> **For normal AFlat code, always prefer constructors.** They are safer, easier to read, and continue to work correctly as your classes evolve. Unless you're intentionally doing something clever or performance-critical, **don't use struct literals.**

# Constructors and Methods

A **constructor** is a special method that runs automatically whenever a new object is created. Its job is to initialize the object's fields so that every object starts in a valid state.

In AFlat, the constructor must be named **`init`**.

> **Note**
>
> You may notice the `&&` and `$` operators being used with `uni_string`. These are part of AFlat's **ownership system**, which manages memory efficiently and safely. Don't worry about understanding them yet—we'll cover ownership in detail in a later chapter. For now, simply use them as shown in the examples.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    // The constructor is called automatically whenever
    // a Student object is created.
    fn init(u64 id, uni_string &&name, u64 average) -> Student {

        // `my` refers to the object currently being created.
        // Use it to access the object's fields.
        my.id = id;
        my.name = $name;
        my.average = average;

        // Constructors should always return `my`.
        return my;
    };
};

fn main() -> int {

    // Calling Student(...) automatically invokes init().
    let s = Student(1, "John", 90);

    uni.print(`Student: {s.name} id: {s.id} average: {s.average}\n`);

    return 0;
};
```

Notice how much simpler object creation has become. Instead of creating a `Student` and assigning each field individually, we simply pass the values to the constructor.

Constructors become even more useful when creating many objects.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    fn init(u64 id, uni_string &&name, u64 average) -> Student {
        my.id = id;
        my.name = $name;
        my.average = average;
        return my;
    };
};

fn main() -> int {

    let johnDoe = Student(1, "John Doe", 90);
    let janeDoe = Student(2, "Jane Doe", 95);

    uni.print(`Student: {johnDoe.name} id: {johnDoe.id} average: {johnDoe.average}\n`);
    uni.print(`Student: {janeDoe.name} id: {janeDoe.id} average: {janeDoe.average}\n`);

    return 0;
};
```

The constructor removed the repetitive field assignments, but we still have another kind of repetition. The code that prints a student's information is duplicated for every student.

When you find yourself writing the same code over and over again, it's often a sign that the code belongs in a **method**.

A **method** is simply a function that belongs to a class. Like constructors, methods have access to the current object through the `my` variable.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    fn init(u64 id, uni_string &&name, u64 average) -> Student {
        my.id = id;
        my.name = $name;
        my.average = average;
        return my;
    };

    // Print information about this Student.
    fn printInfo() -> void {
        uni.print(`Student: {my.name} id: {my.id} average: {my.average}\n`);
    };
};

fn main() -> int {

    let johnDoe = Student(1, "John Doe", 90);
    let janeDoe = Student(2, "Jane Doe", 95);

    // Call a method using the '.' operator.
    johnDoe.printInfo();
    janeDoe.printInfo();

    return 0;
};
```

The program produces the same output as before, but the code is much cleaner. Each `Student` object now knows how to print its own information, so that logic only needs to be written once.

This is one of the biggest advantages of classes: **the data and the functions that operate on that data are kept together.** As your programs grow, this makes your code easier to organize, reuse, and maintain.

# Collections with Vectors

Creating two students is easy, but imagine a classroom with 30 students. Creating a separate variable for every student would quickly become difficult to manage.

Instead, we can store all of our students in a **vector**. A vector is a resizable collection that can hold many objects of the same type.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;
import vector from "Collections/Vector";

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    fn init(u64 id, uni_string &&name, u64 average) -> Student {
        my.id = id;
        my.name = $name;
        my.average = average;
        return my;
    };

    fn printInfo() -> void {
        uni.print(`Student: {my.name} id: {my.id} average: {my.average}\n`);
    };
};

fn main() -> int {

    // Create a vector containing two Student objects.
    // The compiler automatically infers that this is a
    // vector of Students.
    let roster = [
        new Student(1, "John Doe", 90),
        new Student(2, "Jane Doe", 80)
    ];

    // `foreach` visits every element in the collection,
    // one at a time.
    foreach student in roster {
        student.printInfo();
    };

    return 0;
};
```

The output should look like this:

```text
Student: John Doe id: 1 average: 90
Student: Jane Doe id: 2 average: 80
```

Notice that we no longer need separate variables like `johnDoe` and `janeDoe`. Instead, all of our students live in a single collection.

The `foreach` loop borrows each existing student because this Student class
has no `__copy__` method. The vector remains the owner. As the collection grows, the loop does not need to change.

Try adding a few more students to the vector. You'll notice that the `foreach` loop automatically prints every student without any additional code.


> **Note:** Even though we never explicitly write `vector`, the compiler recognizes the square bracket syntax and automatically creates a `vector<Student>` for us.

# Organizing Code with Modules

As programs grow, keeping every class in `main.af` quickly becomes difficult to manage. A better approach is to place related code into **modules**.

A module is simply another AFlat source file that contains code you want to reuse. By moving each class into its own module, your projects become easier to navigate and maintain.

To create a new module, run the following command from your project's root directory:

```bash
aflat module Student
```

This creates a new module at:

```text
src/
└── Student/
    └── mod.af
```

The package manager also updates your project configuration automatically so the new module will be compiled with your project.

Move the `Student` class from `main.af` into `src/Student/mod.af`.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    fn init(u64 id, uni_string &&name, u64 average) -> Student {
        my.id = id;
        my.name = $name;
        my.average = average;
        return my;
    };

    fn printInfo() -> void {
        uni.print(`Student: {my.name} id: {my.id} average: {my.average}\n`);
    };
};
```

Now that the class lives in its own module, we can import it into our program just like any other class from the standard library.

```js
.needs <std>

import Student from "./Student";

fn main() -> int {

    let roster = [
        new Student(1, "John Doe", 90),
        new Student(2, "Jane Doe", 80)
    ];

    foreach student in roster {
        student.printInfo();
    };

    return 0;
};
```

Notice that the `Student` class is no longer defined in `main.af`, yet we can use it exactly as before. Importing a class makes it available to the current source file.

Our program produces the same output, but `main.af` is now much shorter and easier to read. As your projects grow, organizing your code into modules will become increasingly important. A common convention is to place each major class in its own module and keep `main.af` focused on the application's overall flow.

# Class Challenge

You've now learned how to:

* Create classes
* Write constructors
* Organize code into modules

Let's put those skills together!

## Your Challenge

Create a new module named **`Assignment`** by running:

```bash
aflat module Assignment
```

Inside `src/Assignment/mod.af`, create an `Assignment` class with the following fields:

* `uni_string name`
* `u32 grade`

Your class should also include a constructor that accepts both values and stores them in the object's fields.

When you're finished, try creating a few `Assignment` objects from `main.af` just like you did with the `Student` class.

> **Hint:** Your constructor should look very similar to the one you wrote for `Student`. Only the class name and field names need to change.

One implementation for `src/Assignment/mod.af` is:

```aflat
.needs <std>
import uni_string from "uni_string";

class Assignment {
    mutable uni_string name = "";
    mutable u32 grade;

    fn init(uni_string &&name, u32 grade) -> Self {
        my.grade = grade;
        my.name = $name;
        return my;
    };
};
```

The constructor moves the incoming name into the field. Reading `grade` copies
a `u32`, so it needs no ownership transfer.



# Building Relationships Between Classes

So far, our `Student` class only stores information *about* a student. Real programs often need classes to contain other classes.

In this section, we'll give each `Student` a list of `Assignment` objects. Each assignment has its own name and grade, allowing a student to have any number of assignments.

First, import the `Assignment` module and add a vector to store the student's assignments.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;
import vector from "Collections/Vector";
import Assignment from "../Assignment";

class Student {
    mutable u64 id;
    mutable uni_string name = "";
    mutable u64 average;

    // A Student can have many assignments.
    vector::<Assignment> assignments = new vector::<Assignment>();

    fn init(u64 id, uni_string &&name, u64 average) -> Student {
        my.id = id;
        my.name = $name;
        my.average = average;
        return my;
    };

    fn printInfo() -> void {
        uni.print(`Student: {my.name} id: {my.id} average: {my.average}\n`);
    };
};
```

Notice that `assignments` is a `vector` of `Assignment` objects. This means each `Student` owns a collection of assignments rather than just a single assignment.

Next, let's add a method that allows assignments to be added to the vector.

```js
fn addAssignment(Assignment &&assignment) -> void {
    my.assignments.push_back($assignment);
};
```

This method accepts an `Assignment` object and appends it to the student's assignment list.

> **Note**
>
> Once again you'll see the `&&` and `$` operators. These are part of AFlat's ownership system. We'll cover them in detail later. For now, simply use them as shown.

Adding assignments is useful, but we'd also like the student's average to stay up to date automatically. To do that, we'll keep track of the total number of points earned.

Add a new field to the `Student` class:

```js
mutable u64 totalPoints = 0;
```

Now update `addAssignment()` so that it recalculates the average every time a new assignment is added.

```js
fn addAssignment(Assignment &&assignment) -> void {
    my.assignments.push_back($assignment);

    my.totalPoints = my.totalPoints + assignment.grade;

    let count = my.assignments.count();

    my.average = my.totalPoints / count;
};
```

Note the types at work here: `count()` returns a `usize`, and `totalPoints`
and `average` are `u64`. On a 64-bit target the two are the same width, so
the division needs no conversion. Storing the count in an `int` would now be
an error — a `usize` can hold values an `int` cannot, so the compiler asks
for an explicit conversion instead of silently narrowing it.

Now every time an assignment is added, the student's average is updated automatically. Code that uses the `Student` class never has to calculate the average itself.

Finally, let's update our program to use the new functionality.

```js
.needs <std>

import Student from "./Student";
import Assignment from "./Assignment";

fn main() -> int {

    let student = new Student(1, "John Doe", 0);

    student.addAssignment(new Assignment("Math Homework", 95));
    student.addAssignment(new Assignment("Science Project", 88));

    student.printInfo();

    return 0;
};
```

The output should show that the student's average has been updated based on the assignments that were added.

Try adding several more assignments with different grades. You should see the average change automatically each time.


# Encapsulation

Our `Student` class automatically updates the student's average whenever a new assignment is added. Because of this, **nothing outside the class should ever modify the average directly**.

Imagine if code elsewhere in the program could do this:

```js
student.average = 100;
```

The average would no longer match the student's assignments, leaving the object in an invalid state.

This is exactly what **encapsulation** is designed to prevent.

We can hide the `average` field by marking it as `private`.

```js
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;
import vector from "Collections/Vector";
import Assignment from "../Assignment";

class Student {
    mutable u64 id;
    mutable uni_string name = "";

    // Only code inside the Student class can access this field.
    private mutable u64 average;

    mutable u64 totalPoints = 0;
    vector::<Assignment> assignments = new vector::<Assignment>();

    fn init(u64 id, uni_string &&name, u64 average) -> Student {
        my.id = id;
        my.name = $name;
        my.average = average;
        return my;
    };

    fn printInfo() -> void {
        uni.print(`Student: {my.name} id: {my.id} average: {my.average}\n`);
    };

    fn addAssignment(Assignment &&assignment) -> void {
        my.assignments.push_back($assignment);

        my.totalPoints = my.totalPoints + assignment.grade;

        let count = my.assignments.count();

        my.average = my.totalPoints / count;
    };
};
```

Now, if you try to access `average` from outside the class:

```js
student.average = 100;
```

the compiler will report an error because `average` is **private**.

This allows the `Student` class to control how its average is calculated, preventing other code from accidentally placing the object into an invalid state.

However, there is still a problem. Other code may need to **read** the student's average even though it cannot modify it.

The solution is to provide a **getter** method.

```js
fn getAverage() -> u64 {
    return my.average;
};
```

Now other code can safely read the student's average without being able to change it.

```js
uni.print(`Average: {student.getAverage()}\n`);
```

This is the main idea behind **encapsulation**:

* Keep an object's internal data private whenever possible.
* Expose methods that provide a safe way to interact with that data.
* Let the class itself maintain its own invariants, so objects cannot accidentally be placed into an invalid state.

As your programs grow, encapsulation makes your code easier to understand, easier to maintain, and much harder to misuse.

## Building a Student Roster System

Now that we have `Student` and `Assignment` classes, we can combine everything we have learned into a small interactive program.

Our roster system will allow the user to:

* View the current students
* Add a new student
* Add an assignment grade to a student
* Exit the program

Start by deleting the contents of `main.af` and adding the imports we will need.

```js
.needs <std>

import uni_string from "uni_string";
import {print, read_string} from "uni_string" under uni;
import vector from "Collections/Vector";
import Student from "./Student";
import Assignment from "./Assignment";
```

### Creating the Roster

Inside `main()`, create a vector that will hold our `Student` objects.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    return 0;
};
```

Unlike the vector literal we used earlier, this creates an empty vector. Students can be added to it while the program is running.

### Creating the Main Loop

Our program should continue running until the user chooses to quit. We can do this with a `while true` loop.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    // `true` never changes, so this loop continues until
    // it is stopped with a `break` statement.
    while true {

    };

    return 0;
};
```

Inside the loop, we can display every student currently in the roster.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    while true {
        foreach student in roster {
            student.printInfo();
        };
    };

    return 0;
};
```

The loop currently runs forever without asking the user to do anything, so let's add a menu.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    while true {
        uni.print("\n--Student Roster--\n");

        foreach student in roster {
            student.printInfo();
        };

        uni.print("--------------------\n");
        uni.print("Menu : 1. Add a student | 2. Add Grade | quit\n> ");

        let input = uni.read_string("Enter a command: ");
    };

    return 0;
};
```

Each time the loop runs, the program displays the current roster and waits for a command.

## Adding a Student

Rather than placing all of our logic inside `main()`, we can create a separate function for adding students.

Place this function below the imports and above `main()`.

```js
fn addStudent(vector::<Student> roster) -> void {
    let name = uni.read_string("Enter student name: ");

    // For this simple program, the next ID is based on
    // the number of students already in the roster.
    // count() returns a usize; the value flows straight into
    // the Student constructor's u64 id — the two are the same
    // width, so no explicit conversion is needed.
    let id = 1 + roster.count();

    roster.push_back(new Student(id, $name, 0));
};
```

The student begins with an average of `0` because no assignments have been added yet.

> **Ownership note**
>
> The `$` operator transfers ownership of the student's name into the new `Student` object. Ownership will be explained in detail later. For now, use it as shown.

We can call `addStudent()` when the user enters `"1"`.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    while true {
        uni.print("\n--Student Roster--\n");

        foreach student in roster {
            student.printInfo();
        };

        uni.print("--------------------\n");
        uni.print("Menu : 1. Add a student | 2. Add Grade | quit\n> ");

        let input = uni.read_string("Enter a command: ");

        if input == "1" {
            addStudent(roster);
        };
    };

    return 0;
};
```

## Adding a Grade

Adding a grade requires a few more steps:

1. Ask for a student ID.
2. Convert the ID from a string to an integer, then to the `usize` the roster search uses.
3. Find the matching student.
4. Ask for the assignment name and grade, converting the grade to the `u32` an `Assignment` stores.
5. Create the assignment and add it to the student.

Add the following function above `main()`.

```js
fn addGrade(vector::<Student> roster) -> bool {
    let id = uni.read_string("Enter student id: ");

    // Convert the user's input into an integer.
    // Return false if the user did not enter a valid number.
    let id = match id.to_int() {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid ID. Please enter a valid integer.\n");
            return false;
        }
    };

    // The roster search works in usize, the same type count()
    // returns, so convert the id before searching. `as` yields
    // a result when a conversion can fail — a negative id has
    // no usize value — so it is matched just like to_int().
    let id = match id as usize {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid ID. Please enter a valid integer.\n");
            return false;
        }
    };

    /*
     * findFirst() searches the vector and returns an option.
     *
     * The anonymous function is called for each Student.
     * It returns true when the student's ID matches the ID
     * entered by the user. The student's id is a u64 and the
     * wanted id is a usize; the two are the same width, so
     * they compare directly.
     *
     * The ID is passed into the anonymous function by reference.
     * References will be covered in more detail later.
     */
    let student = match roster.findFirst(
        fn (Student s, usize& wantedId) return s.id == wantedId,
        ?id
    ) {
        Some(s) => s,
        None => {
            uni.print("Student not found.\n");
            return false;
        }
    };

    let assignmentName = uni.read_string("Enter assignment name: ");

    let grade = uni.read_string("Enter assignment grade: ");

    // The grade goes through the same two steps as the id:
    // text to int, then a checked conversion to the u32 the
    // Assignment stores.
    let grade = match grade.to_int() {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid grade. Please enter a valid integer.\n");
            return false;
        }
    };

    let grade = match grade as u32 {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid grade. Please enter a valid integer.\n");
            return false;
        }
    };

    // Create the assignment, then transfer ownership
    // to the student's assignment vector.
    let assignment = new Assignment($assignmentName, grade);

    student.addAssignment($assignment);

    // student borrows the existing roster entry; it is already updated.

    return true;
};
```

The function returns `true` when the assignment is added successfully and `false` if something goes wrong.

`findFirst` returns a local option carrying a borrowed Student. The match does
not copy or remove that student. Calling `addAssignment` updates the entry in
place; keep the roster alive and avoid resizing it while using this borrow.

There are several newer concepts in this function, including references, anonymous functions, options, and ownership transfers. You do not need to understand every detail yet. For now, focus on the overall flow:

* Read input
* Validate it
* Find the student
* Create the assignment
* Update the roster

## Handling Every Menu Option

We can now complete the main loop by handling the remaining commands.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    while true {
        uni.print("\n--Student Roster--\n");

        foreach student in roster {
            student.printInfo();
        };

        uni.print("--------------------\n");
        uni.print("Menu : 1. Add a student | 2. Add Grade | quit\n> ");

        let input = uni.read_string("Enter a command: ");

        if input == "1" {
            addStudent(roster);
        } else if input == "2" {
            if !addGrade(roster) {
                uni.print("Failed to add grade.\n");
            };
        } else if input == "quit" | input == "exit" {
            uni.print("Exiting program.\n");
            break;
        } else {
            uni.print("Invalid command. Please try again.\n");
        };
    };

    return 0;
};
```

The `break` statement exits the infinite loop, allowing the program to finish.

## Complete `main.af`

The complete main module should now look like this:

```js
.needs <std>

import uni_string from "uni_string";
import {print, read_string} from "uni_string" under uni;
import vector from "Collections/Vector";
import Student from "./Student";
import Assignment from "./Assignment";

fn addStudent(vector::<Student> roster) -> void {
    let name = uni.read_string("Enter student name: ");

    let id = 1 + roster.count();

    roster.push_back(new Student(id, $name, 0));
};

fn addGrade(vector::<Student> roster) -> bool {
    let id = uni.read_string("Enter student id: ");

    let id = match id.to_int() {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid ID. Please enter a valid integer.\n");
            return false;
        }
    };

    let id = match id as usize {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid ID. Please enter a valid integer.\n");
            return false;
        }
    };

    let student = match roster.findFirst(
        fn (Student s, usize& wantedId) return s.id == wantedId,
        ?id
    ) {
        Some(s) => s,
        None() => {
            uni.print("Student not found.\n");
            return false;
        }
    };

    let assignmentName = uni.read_string("Enter assignment name: ");

    let grade = uni.read_string("Enter assignment grade: ");

    let grade = match grade.to_int() {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid grade. Please enter a valid integer.\n");
            return false;
        }
    };

    let grade = match grade as u32 {
        Ok(value) => value,
        Err(err) => {
            uni.print("Invalid grade. Please enter a valid integer.\n");
            return false;
        }
    };

    let assignment = new Assignment($assignmentName, grade);

    student.addAssignment($assignment);

    // The borrowed roster entry was updated in place.

    return true;
};

fn main() -> int {
    let roster = new vector::<Student>();

    while true {
        uni.print("\n--Student Roster--\n");

        foreach student in roster {
            student.printInfo();
        };

        uni.print("--------------------\n");
        uni.print("Menu : 1. Add a student | 2. Add Grade | quit\n> ");

        let input = uni.read_string("Enter a command: ");

        if input == "1" {
            addStudent(roster);
        } else if input == "2" {
            if !addGrade(roster) {
                uni.print("Failed to add grade.\n");
            };
        } else if input == "quit" | input == "exit" {
            uni.print("Exiting program.\n");
            break;
        } else {
            uni.print("Invalid command. Please try again.\n");
        };
    };

    return 0;
};
```

Run the program and experiment with adding students and assignment grades.

## Challenge

Add a new menu option that allows the user to view every assignment belonging to a particular student.

You may need to:

* Add a method to the `Student` class
* Loop through the student's `assignments` vector
* Print the name and grade of each assignment
* Add another command to the main menu

## Error Handling in AFlat

Some operations can fail.

For example:

* A user may enter text when a number is expected.
* A student ID may not exist.
* A program may attempt to divide by zero.

AFlat represents operations like these with the `result` union.

A result has two possible states:

* `Ok(value)` contains a successful value.
* `Err(error)` contains information about a failure.

The standard `result` union replaces the older `Result` class. The older class stored its value as `any` and relied on reference counting, which required additional allocations and casts. The newer union keeps its success value typed, allowing the compiler to check how it is used.

### Returning a Result

Import `result` and its helper functions from `Utils/result`.

* `accept` creates a successful result.
* `reject` creates an error result.
* `resultWrapper` automatically wraps a plain return value in `Ok`.

A function that may fail can return `result::<T>`. AFlat also provides the shorthand `T!`.

For example:

```js
.needs <std>

import Render from "Utils/Error/Render";
import Error from "Utils/Error";
import result from "Utils/result";
import {accept, reject} from "Utils/result" under res;
import {resultWrapper} from "Utils/result" under result;

fn divide(int a, int b) -> int! {
    if b == 0
        return res.reject::<int>(
            new Error("Cannot divide by zero")
        );

    // Returning a plain int from a function with an `int!`
    // return type automatically wraps the value in `Ok`.
    return a / b;
};
```

The return type `int!` is shorthand for:

```js
result::<int>
```

When the division succeeds, the returned integer is automatically wrapped in `Ok`. When the division fails, `reject` creates an `Err` result containing an `Error`.

### Handling a Result

Because a result can contain either a successful value or an error, we use `match` to handle both possibilities. Keep the preceding imports and `divide()` function in `main.af`, then add the `uni_string` imports and `main()` function below them.

```js
import uni_string from "uni_string";
import {print} from "uni_string" under uni;

fn main() -> int {
    match divide(10, 0) {
        Ok(value) => {
            uni.print(`Value: {value}\n`);
        },

        Err(err) => {
            uni.print(`{err}\n`);
        }
    };

    return 0;
};
```

Unlike an exception system, returning an error does not unwind the stack. An error is simply another value that is returned to the caller and handled explicitly.

## The Bubble Operator

AFlat provides the **bubble operator**, `!`, for functions that return results.

Appending `!` to a result-producing expression does one of two things:

* If the result is `Ok`, it extracts the successful value.
* If the result is `Err`, it immediately returns that error from the current function.

For example:

```js
int value = input.to_int()!;
```

This is similar to writing:

```js
int value = match input.to_int() {
    Ok(number) => number,
    Err(err) => return err
};
```

The bubble operator reduces repetitive error-handling code while preserving explicit result-based control flow.

> **Important**
>
> The bubble operator can only be used inside a function that also returns a compatible result type. The current function must be able to return the error being propagated.

## Adding Error Handling to the Student Roster

Our current `addGrade()` function returns a `bool`. That tells the caller whether the operation succeeded, but it does not explain why it failed.

We can improve it by returning `bool!`, which is shorthand for `result::<bool>`.

The function can then:

* Return `true` when the grade is added.
* Propagate conversion errors with `!`.
* Report a missing student itself and return `false`.

First, make sure the main module imports the result helpers.

```js
import result from "Utils/result";
import {accept, reject} from "Utils/result" under res;
```

Now update `addGrade()`:

```js
fn addGrade(vector::<Student> roster) -> bool! {
    let id = uni.read_string("Enter student id: ");

    // to_int() returns a result, and the checked conversion
    // to usize returns one too. The bubble operator unwraps
    // each in turn; if either fails, its error is returned
    // to the caller (not stack unwinding, just returning).
    let id = id.to_int()!;
    let id = id as usize!;

    let student = match roster.findFirst(fn (Student s, usize& i) {
        return s.id == i;
    }, ?id) {
        Some(s) => s,
        None => {
            uni.print("Student not found.\n");
            return false;
        }
    };

    let assignmentName = uni.read_string("Enter assignment name: ");

    let grade = uni.read_string("Enter assignment grade: ");
    let grade = grade.to_int()!;
    let grade = grade as u32!;

    let assignment = new Assignment($assignmentName, grade);

    student.addAssignment($assignment);

    // student is a borrow of the existing entry, so no replacement is needed.

    // Because this function returns `bool!`, the plain bool
    // is automatically wrapped in `Ok`.
    return true;
};
```

Notice that the conversion errors are no longer printed inside `addGrade()`. They travel back to the caller as the function's result, and the caller decides how they should be shown. The one message `addGrade()` still prints itself is "Student not found." — a lookup outcome rather than a conversion failure, reported with a plain `false`.

This separation makes the function easier to reuse. A graphical application, for example, could display the same error in a dialog instead of printing it to the terminal.

## Handling the Result in `main()`

Because `addGrade()` now returns a result, `main()` must handle both the success and error cases.

```js
fn main() -> int {
    let roster = new vector::<Student>();

    while true {
        uni.print("\n--Student Roster--\n");

        foreach s in roster {
            s.printInfo();
        };
        uni.print("--------------------\n");
        uni.print("Menu : 1. Add a student | 2. Add Grade | quit\n> ");
        let input = uni.read_string("Enter a command: ");
        if input == "1" {
            addStudent(roster);
        } else if input == "2" {
            match addGrade(roster) {
                Ok => {
                    uni.print("Grade added successfully.\n");
                },
                Err(e) => {
                    uni.print(`Error: {e}\n`);
                },
            };
        } else if input == "quit" | input == "exit" {
            uni.print("Exiting program.\n");
            break;
        } else {
            uni.print("Invalid command. Please try again.\n");
        };
    };

    return 0;
};
```

Here the `Ok` arm does not bind the value at all: a successful call always wraps the same `true`, and the arm only needs to acknowledge it. Bind it — `Ok(success)` — when the value matters.

The important difference is that the caller now receives useful information when the operation fails. The errors that reach `main()` are the conversion failures:

* The student ID was not a valid integer, or fell outside the `usize` range.
* The assignment grade was not a valid integer, or fell outside the `u32` range.

A student ID that parses but does not exist is reported by `addGrade()` itself, which prints "Student not found." and returns `false`.

## Why Use Results?

Returning a `bool` only tells the caller that something failed:

```js
false
```

Returning a result can explain what happened:

```text
Error: Student not found
```

Results allow errors to remain part of normal program flow. They make failure visible in the function's return type and require the caller either to handle the error or deliberately propagate it.

Use results when a function can fail in a meaningful way and the caller may need to know why.

# Your First Async Program

Some operations take time: reading a file, waiting for a timer, or coordinating
several pieces of work. AFlat's native async functions let a task pause without
blocking every other scheduled task.

## Declaring an Async Function

Add `async` before `fn`:

```aflat
async fn getAnswer() -> int {
    return 42;
};
```

Calling `getAnswer()` creates a task. It does not run the function body yet:

```aflat
const let answerTask = getAnswer();
```

This is the first important async rule: **creating a task and starting a task
are separate operations**.

## Running a Task from Main

A synchronous `main` can use `run` to start a task and wait for its result:

```aflat
.needs <std>

import uni_string from "uni_string";
import {print} from "uni_string" under uni;

async fn getAnswer() -> int {
    return 42;
};

fn main() -> int {
    const int answer = run getAnswer();
    uni.print(`{answer}\n`);
    return 0;
};
```

`run` is a bridge from synchronous code into asynchronous code. It blocks the
calling thread, so use it at an outer boundary such as `main`, not throughout
an async call chain.

You can also make `main` asynchronous:

```aflat
async fn main() -> int {
    const int answer = await getAnswer();
    return 0;
};
```

The compiler generates a normal program entry point that runs async `main` to
completion. Async `main` cannot take arguments.

## Awaiting Another Task

Inside an async function, use `await`:

```aflat
async fn getBase() -> int {
    return 20;
};

async fn getAnswer() -> int {
    const int base = await getBase();
    return base + 22;
};
```

While `getBase` is incomplete, `getAnswer` is suspended. Its local variables
are saved and restored when it resumes.

The compiler rejects `await` in a synchronous function. It also rejects `run`
inside an async function; use `await` there.

## Starting More Than One Task

Use `spawn` to schedule work and keep its task handle:

```aflat
async fn left() -> int {
    yield;
    return 20;
};

async fn right() -> int {
    yield;
    return 22;
};

async fn total() -> int {
    const let leftTask = spawn left();
    const let rightTask = spawn right();

    const int a = await leftTask;
    const int b = await rightTask;
    return a + b;
};
```

`yield` voluntarily gives other scheduled tasks a chance to run. AFlat's
native scheduler is cooperative, so long-running CPU loops should yield at
sensible iteration or batch boundaries.

## Fire-and-Forget Work

Use `detach` when the result truly does not matter:

```aflat
async fn recordMetric() -> void {
    yield;
    return;
};

fn handleEvent() -> void {
    detach recordMetric();
    return;
};
```

Detached tasks may outlive the scope that created them. Do not pass a pointer,
buffer, or object that will be destroyed before the detached task finishes.
When completion matters, keep the task and await it instead.

## Async Errors

Async does not replace AFlat's `result<T>` errors. The two layers compose:

```aflat
async fn loadName() -> string! {
    // Return a normal result<string> from this async function.
};

async fn greet() -> string! {
    // await removes task<...> and leaves result<string>.
    const let loaded = await loadName();
    const string name = loaded!;
    return name;
};
```

Conceptually, `loadName()` returns `task<result<string>>`. First `await` the
task, then match or bubble the result exactly as you learned in the error
handling chapter.

## Waiting Without Blocking

`pause` is the low-level primitive used by timers and native I/O:

```aflat
.needs <Async>

async fn delay(const int milliseconds) -> void {
    pause beginTimer(milliseconds);
    return;
};
```

Most programs should use a standard async function and await it. You only need
`pause` when implementing a native operation that knows how to wake the task
after an external event.

The `files` module includes `readBytesAtAsync`, `writeBytesAtAsync`, and
`readToEndAsync`. Buffers used by asynchronous file operations must stay alive
until the task completes, and write buffers must not change while the write is
in flight.

## Async Checklist

When writing async code, remember:

* A bare async call creates a dormant task.
* Use `await` inside async functions.
* Use `run` at synchronous boundaries.
* Use `spawn` when you need a task handle.
* Use `detach` only for intentional fire-and-forget work.
* Use `yield` to make long CPU work cooperative.
* Keep captured objects and buffers alive until completion.
* Blocking synchronous I/O still blocks the scheduler worker.
* An async function currently supports six captured integer/address arguments;
  a method receiver uses one of those slots.
* Float arguments and float return values are not supported by async functions
  yet.

The complete guide covers cancellation, custom wakeups, module exports,
thread-safety, diagnostics, and async file I/O in more depth. See
[Asynchronous Programming in AFlat](Async.md).

# AFlat Ownership Model

Ownership is responsibility for cleanup. It applies to both heap and stack
objects. Classes and unions are unique by default; primitive values such as
`int` copy by value. See [Ownership.md](Ownership.md) for the complete guide.

## Creating and cleaning up objects

```aflat
const let heapStudent = new Student(1, "John Doe", 90);
const local let stackStudent = Student(2, "Jane Doe", 95);
```

Both students own their fields. At scope exit, the compiler destroys owned
unique objects and their owned fields. Only the heap student's outer storage
is freed; stack cleanup never frees the stack address. The stack student's
name can still allocate: local outer storage does not make every field local.

A `local` binding requires stack storage. `-> local Student` returns into the
caller's stack destination; `-> Student` returns an owned heap object. You
cannot return a stack student as an owned heap pointer.

## Transferring ownership

An `&&` parameter consumes an owner. Transfer a named object with `$value`, or
pass an owned temporary directly:

```aflat
const let student = new Student(1, "John Doe", 0);
roster.push_back($student);
roster.push_back(new Student(2, "Jane Doe", 0));
```

The vector becomes responsible for both students. The sold `student` binding
cannot be used afterward. To consume stack storage, a parameter must instead
say `local T &&`; `$` does not turn a stack object into a heap object.

The same rule explains assignment insertion:

```aflat
const let assignment = new Assignment($assignmentName, grade);
student.addAssignment($assignment);
```

Here `student` refers to a live student from a different binding. The assignment
moves into that student's assignments vector. The student itself does not move.

## Borrowing objects

A regular object parameter borrows:

```aflat
fn printStudent(const Student student) -> void {
    student.printInfo();
};
```

The function may use the student but cannot sell it or return it as an owned
object. `const` restricts rebinding; it still permits ordinary methods.
`immutable` additionally restricts access to safe methods.

A `loan T` return borrows T. An `option::<&T>` or `result::<&T>` stores a
borrowed payload. Owning the wrapper does not mean owning its referent, and
neither wrapper extends that referent's lifetime.

## Borrowing a student from the roster

Our Student class has no `__copy__`, so `roster.findFirst(...)` returns
`local option::<&Student>`. Matching `Some(student)` gives a view into the
existing vector element. `student.addAssignment(...)` updates it in place.

There is no `roster.set(..., $student)` step: the borrowed student is not an
independent owner and cannot be sold back to the vector. Keep the vector alive
and do not resize or remove its elements while using the borrow. If an element
type implements `__copy__`, lookup can instead return an independent owned
copy; that is a different update workflow.

## Fields and methods

Reading `container.item` borrows the field. A caller cannot move it using
`$container.item`. An explicit method on the containing class may transfer
`$my.item`, but it must maintain the instance's validity after the transfer.
Embedded `local` fields move with their containing object.

An ordinary method borrows its receiver. A `sink fn` consumes it; calling a
sink method on a named owner requires `$owner.method()`. For an owning option,
`wrapped.unwrap()` borrows its object payload and `$wrapped.unwrap()` takes it.

## Optional values and results

`?T` parameters accept a raw value or an omitted argument. The compiler creates
a local option wrapper inside the callee. Zero/NULL becomes `None`; an explicit
`Some(0)` is required to distinguish a present zero from absence.

Ordinary `T?` and `T!` returns use heap option/result wrappers. Add `local`
(`-> local T?` or `-> local T!`) to select stack storage. `!` denotes a result,
not ownership. Local wrappers still clean up owned payloads, which may allocate
independently.

A plain match borrows an object payload from a named wrapper. Taking ownership
requires a consuming match with `&&` payload binding, or a sink extraction
method. The bubble operator handles the transfer when propagating an error.

## What the compiler checks

The compiler rejects invalid sales, owning returns of borrowed objects,
heap escapes of stack storage, and tracked loans to function-local referents.
Raw addresses, unsafe casts, foreign calls, loan fields, and concurrent
mutation still require programmer care. See [the ownership guide](Ownership.md)
for the exact distinctions and more examples.

## Done So Soon?

Not quite.

You now know enough AFlat to:

* Create variables and control program flow
* Build classes and constructors
* Organize code with modules
* Store objects in vectors
* Use encapsulation
* Handle errors with results
* Compose native tasks with async, await, spawn, and run
* Work with basic ownership transfers
* Build a small interactive application

There is still much more to explore, including additional collections,
generics, unions, pattern matching, memory management, transforms, low-level
async I/O, process-oriented concurrency, and other advanced language features.

More tutorials are coming.
